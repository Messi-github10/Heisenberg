#include "RenderThread.hpp"

#include <Execution/JobSystem/JobSystem.hpp>

#include <algorithm>
#include <chrono>
#include <future>
#include <stdexcept>
#include <utility>

namespace heisenberg::MultithreadedRendering {

struct RenderThread::Frames {
    Frames(Planner p, FrameConfig config)
        : scheduler(config.capacity, config.policy), pipeline(config.maxInFlight), planner(std::move(p)),
          backend(config.driver) {}

    FrameScheduler scheduler; // Protected by mutex_ for admission and clock changes.
    FramePipeline pipeline;   // Only touched by the render thread.
    FrameBuilder builder;
    Planner planner;
    DriverThread backend;
    bool scheduled = false;
};

RenderThread::RenderThread() = default;

RenderThread::RenderThread(ThreadManager& manager, uint64_t instance)
    : manager_(&manager), instance_(instance) {}

RenderThread::~RenderThread() {
    stop();
}

void RenderThread::start(ClockTask clock) {
    startImpl(std::move(clock), {}, {});
}

void RenderThread::startFrames(Planner planner, FrameConfig config, ClockTask clock) {
    if (!planner) {
        throw std::invalid_argument("Missing frame planner");
    }
    startImpl(std::move(clock), std::move(planner), config);
}

ThreadEntry RenderThread::entry() {
    return {
        [this](std::stop_token stop) {
            std::stop_callback stopping(stop, [this] { requestStop(); });
            run();
        },
        [this] { cv_.notify_all(); },
        [this] {
            if (frames_) {
                frames_->backend.close();
            }
        }
    };
}

void RenderThread::startImpl(ClockTask clock, Planner planner, FrameConfig config) {
    if (isCurrentThread()) {
        throw std::logic_error("Cannot restart RenderThread from its worker");
    }
    std::lock_guard lifecycle(lifecycleMutex_);
    if (isRunning()) {
        if (planner) {
            throw std::logic_error("RenderThread already started");
        }
        return;
    }
    join();
    if (!manager_) {
        owned_ = std::make_unique<ThreadManager>();
        owned_->start(ThreadConfig{1});
        manager_ = owned_.get();
    }
    auto frames = planner ? std::make_unique<Frames>(std::move(planner), config) : nullptr;
    ThreadKey key{ThreadRole::Driver, instance_};
    if (frames) {
        manager_->startThread(key, "DriverThread", frames->backend.entry());
    }
    bool backendStarted = bool(frames);
    try {
        if (frames) {
            frames->backend.waitReady();
        }
        std::lock_guard lock(mutex_);
        frames_ = std::move(frames);
        clock_ = std::move(clock);
        playing_ = false;
        manager_->startThread({ThreadRole::Render, instance_}, "RenderThread", entry());
        registered_ = running_ = true;
    } catch (...) {
        if (backendStarted) {
            manager_->stopThread(key);
        }
        frames_.reset();
        clock_ = {};
        throw;
    }
}

void RenderThread::requestStop() {
    std::lock_guard lock(mutex_);
    if (!running_) {
        return;
    }
    running_ = playing_ = false;
    if (frames_) {
        frames_->scheduler.stop();
        scheduleLocked();
    }
    cv_.notify_all();
}

void RenderThread::join() {
    if (!registered_) {
        return;
    }
    // Application shutdown may already have joined and removed both entries.
    auto joinRole = [&](ThreadRole role) {
        try {
            auto status = manager_->stopThread({role, instance_});
            if (status.error) {
                recordException(status.error);
            }
        } catch (const std::out_of_range&) {
        }
    };
    joinRole(ThreadRole::Render);
    if (frames_) {
        joinRole(ThreadRole::Driver);
    }
    registered_ = false;
    frames_.reset();
    clock_ = {};
    if (owned_) {
        owned_.reset();
        manager_ = nullptr;
    }
}

void RenderThread::stop() {
    if (isCurrentThread()) {
        return requestStop();
    }
    std::lock_guard lifecycle(lifecycleMutex_);
    requestStop();
    join();
}

void RenderThread::scheduleLocked() {
    if (frames_->scheduled) {
        return;
    }
    frames_->scheduled = true;
    pending_.push_back([this] { pump(); });
    cv_.notify_one();
}

Admission RenderThread::submit(FrameRequest r) {
    std::lock_guard lock(mutex_);
    if (!running_ || !frames_) {
        return Admission::Stopped;
    }
    auto admission = frames_->scheduler.submit(std::move(r));
    if (admission == Admission::Accepted) {
        scheduleLocked();
    }
    return admission;
}

void RenderThread::advance(uint64_t generation, MediaTime now) {
    std::lock_guard lock(mutex_);
    if (!running_ || !frames_) {
        return;
    }
    frames_->scheduler.advance(generation, now);
    scheduleLocked();
}

bool RenderThread::cancel(uint64_t id) {
    std::lock_guard lock(mutex_);
    if (!running_ || !frames_ || !frames_->scheduler.cancel(id)) {
        return false;
    }
    scheduleLocked();
    return true;
}

hw::DriverApi& RenderThread::driver() {
    if (!isCurrentThread() || !frames_) {
        throw std::logic_error("Driver requires a frame render thread");
    }
    return frames_->backend.api();
}

FrameStatisticsSummary RenderThread::statistics() {
    FrameStatisticsSummary result;
    postSync([&] {
        if (frames_) {
            result = frames_->pipeline.statistics();
        }
    });
    return result;
}

// Internal completions must remain deliverable after external admission closes.
void RenderThread::notify(Task task) {
    std::lock_guard lock(mutex_);
    pending_.push_back([this, task = std::move(task)] {
        task();
        std::lock_guard lock(mutex_);
        scheduleLocked();
    });
    cv_.notify_one();
}

void RenderThread::deliver(Delivery delivery) {
    try {
        delivery.receive(std::move(delivery.result));
    } catch (...) {
        recordException(std::current_exception());
    }
}

void RenderThread::publishReady() {
    auto& frames = *frames_;
    auto& pipeline = frames.pipeline;
    bool blocked = false;
    for (auto id : pipeline.order()) {
        auto& f = *pipeline.find(id);
        auto statusOfFrame = [&] { return currentStatus(f); };
        if (auto status = statusOfFrame(); status != FrameStatus::Succeeded) {
            pipeline.cancel(id, status);
        }
        if (f.published) {
            continue;
        }
        if (!f.built) {
            blocked = true;
        }
        if (blocked) {
            continue;
        }
        if (f.status == FrameStatus::Succeeded) {
            try {
                FrameBuilder::publish(
                    f, pipeline, frames.backend, [this](Task t) { notify(std::move(t)); },
                    [this](auto... args) { frames_->pipeline.update(args...); }, statusOfFrame
                );
            } catch (...) {
                f.fail(std::current_exception());
            }
        }
        f.commands.clear();
        try {
            frames.builder.finish(f);
        } catch (...) {
            f.fail(std::current_exception());
        }
        f.published = true;
    }
    pipeline.drain([this](Delivery d) {
        {
            std::lock_guard lock(mutex_);
            auto& scheduler = frames_->scheduler;
            auto status = scheduler.status(d.result.requestId);
            if (status != FrameStatus::Succeeded && d.result.status == FrameStatus::Succeeded) {
                d.result.status = status;
                d.result.output = {};
            }
            scheduler.finish(d.result.requestId);
        }
        deliver(std::move(d));
    });
}

FrameStatus RenderThread::currentStatus(const RenderFrameContext& f) {
    std::lock_guard lock(mutex_);
    return frames_->scheduler.status(f.request.snapshot->requestId);
}

void RenderThread::build(RenderFrameContext& f, std::shared_ptr<pr::RenderTaskContext> ctx, pr::Stage stage) {
    auto done = [this, ctx, stage](JobResult result) { built(ctx, stage, std::move(result)); };
    if (ctx->plan.serial) {
        pr::RenderTaskGraph::runInline(*ctx, stage);
        // Return through the same event loop as worker completions, without a JobSystem submission.
        notify([done = std::move(done)] { done({JobStatus::Succeeded, {}, {}}); });
        return;
    }
    auto category = f.request.source == FrameSource::Export  ? JobCategory::Export
                    : f.request.source == FrameSource::Cache ? JobCategory::Background
                                                             : JobCategory::Preview;
    f.job = pr::RenderTaskGraph::submit(
        manager_->jobs(), ctx, stage, category, [this](Task t) { notify(std::move(t)); }, std::move(done)
    );
}

void RenderThread::built(std::shared_ptr<pr::RenderTaskContext> ctx, pr::Stage stage, JobResult result) {
    auto& frames = *frames_;
    auto* f = frames.pipeline.find(ctx->frame);
    if (!f || f->request.snapshot != ctx->snapshot) {
        return;
    }
    f->job.reset();
    try {
        auto status = currentStatus(*f);
        if (status != FrameStatus::Succeeded) {
            frames.pipeline.cancel(f->id, status);
        } else if (result.status == JobStatus::Cancelled) {
            frames.pipeline.cancel(f->id);
        } else if (result.status == JobStatus::Rejected) {
            throw std::runtime_error("Frame job rejected");
        } else if (result.status != JobStatus::Succeeded) {
            f->fail(result.error);
        } else if (stage == pr::Stage::Prepare) {
            if (f->planGraph) {
                FramePlan plan;
                plan.graph = f->planGraph(ctx->prepared);
                f->planGraph = {};
                plan.policy = f->graphPolicy;
                plan.output = std::move(f->output);
                frames.builder.collect(*f, *ctx);
                f->commands.clear();
                ctx = frames.builder.prepare(*f, std::move(plan), driver(), manager_->jobs().workerCount());
            } else {
                ctx->resolve(ctx->prepared, ctx->bindings);
                ctx->resolve = {};
            }
            status = currentStatus(*f);
            if (status == FrameStatus::Succeeded) {
                build(*f, ctx, pr::Stage::Build);
                return;
            }
            frames.pipeline.cancel(f->id, status);
        } else {
            frames.builder.collect(*f, *ctx);
        }
    } catch (...) {
        f->fail(std::current_exception());
    }
    // A failed sibling may leave sealed lists in other slots. Release their pins
    // before delivering the result, even if the job handle still owns the context.
    ctx->results.clear();
    f->built = true;
    f->stats.build = Clock::now() - f->started;
}

void RenderThread::pump() {
    auto& frames = *frames_;
    std::vector<Delivery> dropped;
    {
        std::lock_guard lock(mutex_);
        frames.scheduled = false;
        dropped = frames.scheduler.takeDropped();
    }
    for (auto& delivery : dropped) {
        deliver(std::move(delivery));
    }
    publishReady();
    while (frames.pipeline.available()) {
        std::optional<FrameRequest> request;
        {
            std::lock_guard lock(mutex_);
            request = frames.scheduler.next();
        }
        if (!request) {
            break;
        }
        auto& frame = frames.pipeline.acquire(std::move(*request));
        try {
            auto plan = frames.planner(*frame.request.snapshot, frame.id);
            auto ctx =
                frames.builder.prepare(frame, std::move(plan), driver(), manager_->jobs().workerCount());
            auto stage = ctx->resolve || frame.planGraph ? pr::Stage::Prepare : pr::Stage::PrepareAndBuild;
            build(frame, std::move(ctx), stage);
        } catch (...) {
            frame.fail(std::current_exception());
            frame.built = true;
            frame.stats.build = Clock::now() - frame.started;
            publishReady();
        }
    }
}

void RenderThread::post(Task task) {
    if (!task) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) {
            throw std::runtime_error("RenderThread is not accepting commands");
        }
        pending_.push_back(std::move(task));
    }
    cv_.notify_all();
}

void RenderThread::postSync(Task task) {
    if (!task) {
        return;
    }
    if (isCurrentThread()) {
        task();
        return;
    }
    auto command = std::make_shared<std::packaged_task<void()>>(std::move(task));
    auto done = command->get_future();
    // Enqueue and shutdown are serialized by the same mutex. Once accepted,
    // this shared completion survives shutdown and always completes or throws.
    post([command] { (*command)(); });
    done.get();
}

void RenderThread::setPlaying(bool playing) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        playing_ = running_ && playing;
        ++clockEpoch_;
    }
    cv_.notify_all();
}

bool RenderThread::isCurrentThread() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return workerId_ == std::this_thread::get_id();
}

bool RenderThread::isRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

std::exception_ptr RenderThread::takeException() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (exceptions_.empty()) {
        return {};
    }
    auto result = exceptions_.front();
    exceptions_.pop_front();
    return result;
}

void RenderThread::recordException(std::exception_ptr exception) {
    std::lock_guard<std::mutex> lock(mutex_);
    exceptions_.push_back(std::move(exception));
}

void RenderThread::run() {
    using Clock = std::chrono::steady_clock;
    auto nextTick = Clock::now();
    uint64_t deadlineEpoch = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerId_ = std::this_thread::get_id();
    }
    for (;;) {
        Task task;
        ClockTask tick;
        uint64_t tickEpoch = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (deadlineEpoch != clockEpoch_) {
                nextTick = Clock::now();
                deadlineEpoch = clockEpoch_;
            }
            if (!pending_.empty()) {
                task = std::move(pending_.front());
                pending_.pop_front();
            } else if (!running_) {
                if (frames_ && !frames_->scheduler.empty()) {
                    cv_.wait(lock, [this] { return !pending_.empty(); });
                    continue;
                }
                workerId_ = {};
                return;
            } else if (!playing_) {
                cv_.wait(lock, [this] { return !pending_.empty() || playing_ || !running_; });
                nextTick = Clock::now();
                continue;
            } else if (Clock::now() < nextTick) {
                cv_.wait_until(lock, nextTick, [this, deadlineEpoch] {
                    return !pending_.empty() || !playing_ || !running_ || clockEpoch_ != deadlineEpoch;
                });
                continue;
            } else {
                tick = clock_;
                tickEpoch = clockEpoch_;
            }
        }
        if (task) {
            try {
                task();
            } catch (...) {
                recordException(std::current_exception());
            }
        } else {
            int waitMs = -1;
            try {
                if (tick) {
                    waitMs = tick();
                }
            } catch (...) {
                recordException(std::current_exception());
            }
            std::lock_guard<std::mutex> lock(mutex_);
            deadlineEpoch = clockEpoch_;
            if (tickEpoch != clockEpoch_) {
                // Decoder wake/state change during the unlocked pump wins over
                // both an old idle result and an old positive sleep duration.
                nextTick = Clock::now();
            } else {
                if (waitMs < 0) {
                    playing_ = false;
                }
                // A zero-delay clock must not busy-spin or starve other producers.
                nextTick = Clock::now() + std::chrono::milliseconds(std::max(waitMs, 1));
            }
        }
    }
}

} // namespace heisenberg::MultithreadedRendering
