#include "ExportSession.hpp"
#include "Scheduling/ExportScheduler.hpp"
#include "Output/StagedOutput.hpp"
#include "Pipeline/ExportPipeline.hpp"
#include "Consumer/IExportConsumer.hpp"
#include "Progress/ExportProgressTracker.hpp"
#include "Session/VideoPassState.hpp"

#include <Media/Encoder/Encoding.hpp>
#include <Media/MediaSource/AudioStreamState.hpp>

#include <atomic>
#include <condition_variable>
#include <mutex>

namespace heisenberg {
namespace {
std::atomic<uint64_t> nextId{1};
thread_local const void* worker = nullptr;

struct WorkerScope {
    const void* previous = worker;

    explicit WorkerScope(const void* id) {
        worker = id;
    }

    ~WorkerScope() {
        worker = previous;
    }
};

struct Cancelled {};

template <class Callback, class Value> void notify(const Callback& callback, const Value& value) noexcept {
    if (!callback) {
        return;
    }
    try {
        callback(value);
    } catch (...) {
        // An observer cannot change the file outcome or strand a future.
    }
}
} // namespace

struct ExportSession::Impl {
    const ExportSessionConfig config;
    const ExportCallbacks callbacks;
    mutable std::mutex mutex;
    std::condition_variable cv;
    bool started = false, pauseRequested = false, terminal = false, failed = false;
    std::atomic<bool> cancelled{false};
    std::stop_source stop;
    std::promise<ExportStartResult> ready;
    std::promise<ExportResult> done;
    std::shared_future<ExportResult> completed = done.get_future().share();
    std::shared_future<void> joined;
    ExportProgress snapshot;
    ExportResult result;

    // Only the export thread modifies these until publication.
    ExportProgressTracker tracker;
    bool readySent = false;

    Impl(ExportSessionConfig c, ExportCallbacks cb) : config(std::move(c)), callbacks(std::move(cb)) {
        tracker.current.sessionId = snapshot.sessionId = nextId++;
    }

    void check() const {
        if (cancelled) {
            throw Cancelled{};
        }
    }

    bool requestCancel() {
        {
            std::lock_guard lock(mutex);
            if (!started || terminal || failed || snapshot.state == ExportState::Committing) {
                return false;
            }
            cancelled = true;
            snapshot.state = ExportState::Cancelling;
        }
        stop.request_stop();
        cv.notify_all();
        return true;
    }

    // Mark the failure before potentially slow encoder, GPU and file cleanup.
    struct FailureGuard {
        Impl& owner;

        ~FailureGuard() {
            if (!std::uncaught_exceptions()) {
                return;
            }
            std::lock_guard lock(owner.mutex);
            if (!owner.cancelled) {
                owner.failed = true;
            }
        }
    };

    void publish(ExportState phase) {
        auto& current = tracker.current;
        if (phase != ExportState::Running) {
            current.etaSeconds.reset();
        }
        {
            std::lock_guard lock(mutex);
            check();
            current.state = phase;
            ++current.sequence;
            snapshot = current;
        }
        notify(callbacks.progress, current);
        check();
    }

    void checkpoint() {
        check();
        const auto old = tracker.current.fraction;
        tracker.update();
        if (old != tracker.current.fraction) {
            publish(ExportState::Running);
        }
        std::unique_lock lock(mutex);
        if (!pauseRequested) {
            return;
        }
        lock.unlock();
        publish(ExportState::Paused);
        lock.lock();
        cv.wait(lock, [&] { return !pauseRequested || cancelled; });
        lock.unlock();
        check();
        tracker.resetRate();
        publish(ExportState::Running);
    }

    void finish(ExportResult final) {
        auto& p = tracker.current;
        tracker.update();
        p.etaSeconds.reset();
        if (final.state == ExportState::Cancelled) {
            p.state = ExportState::Cancelling;
            ++p.sequence;
            notify(callbacks.progress, p);
        }
        if (final.succeeded()) {
            p.fraction = 1;
        }
        p.state = final.state;
        ++p.sequence;
        final.statistics = p;
        {
            std::lock_guard lock(mutex);
            terminal = true;
            snapshot = p;
            result = final;
        }
        if (!readySent) {
            ready.set_value(
                {final.state == ExportState::Cancelled ? ExportStartStatus::Cancelled
                                                       : ExportStartStatus::Failed,
                 final.error}
            );
        }
        done.set_value(final);
        notify(callbacks.progress, p);
        notify(callbacks.finished, final);
    }

    // Record the first fatal cause and classify the outcome under one lock.
    // If cancellation was accepted first the state stays Cancelled and the
    // failure is kept as a diagnostic; otherwise the failure is decisive and
    // requestCancel() will reject any later cancellation.
    void failure(ExportResult& final, ExportFailure failure) {
        std::lock_guard lock(mutex);
        if (final.error.empty() && !failure.message.empty()) {
            final.error = failure.message;
        }
        if (!failure.message.empty()) {
            final.failures.push_back(std::move(failure));
        }
        if (cancelled) {
            final.state = ExportState::Cancelled;
        } else {
            failed = true;
            final.state = ExportState::Failed;
        }
    }

    void startupFailure(std::string message) {
        WorkerScope scope(this);
        ExportResult final;
        final.stage = "schedule";
        failure(
            final, {final.stage, -1, "", -1, 0, NativeOperation::Unknown, InputAcceptance::NotApplicable,
                    std::move(message)}
        );
        finish(std::move(final));
    }

    void execute(ExportResult& final) {
        publish(ExportState::Preparing);
        auto report = heisenberg::preflight(config);
        final.warnings = std::move(report.warnings);
        if (!report.ok()) {
            throw std::runtime_error(report.errors.front().reason);
        }
        check();
        OutputReservation reservation(config);
        std::vector<std::unique_ptr<StagedOutput>> files;
        for (size_t i = 0; i < config.output.targets.size(); ++i) {
            check();
            files.push_back(std::make_unique<StagedOutput>(reservation, i, final.warnings));
        }
        std::unique_ptr<VideoPassState> passes;
        if (config.output.targets.front().twoPass) {
            passes = std::make_unique<VideoPassState>(report.resolved, final.warnings);
            tracker.current.passes = 2;
        }
        for (int pass = 1; pass <= tracker.current.passes; ++pass) {
            const bool analysis = pass < tracker.current.passes;
            if (pass == 2) {
                passes->seal();
                verifyMediaVersions(config);
                passes->verify();
            }
            tracker.current.pass = pass;
            final.stage = "initialize composition";
            ExportPipeline pipeline(config, [this] { return cancelled.load(); });
            check();
            final.stage = "initialize encoding";
            auto consumer =
                prepareFileConsumer(report.resolved, config.plan.settings, tracker, final, passes.get());
            FailureGuard guard{*this};
            if (!readySent) {
                std::lock_guard lock(mutex);
                check();
                ready.set_value({ExportStartStatus::Ready, {}, report.resolved});
                readySent = true;
            }
            if (!analysis) {
                final.stage = "write header";
                for (size_t i = 0; i < files.size(); ++i) {
                    check();
                    consumer->open(i, files[i]->handle());
                }
            }
            tracker.resetRate();
            publish(ExportState::Running);
            consumer->run(pipeline, [this] { checkpoint(); }, stop.get_token());
            publish(ExportState::Draining);
            consumer->drain([this] { check(); });
            pipeline.collectWarnings(final.warnings);
            if (analysis) {
                continue;
            }
            final.stage = "finalize";
            publish(ExportState::Finalizing);
            consumer->finish([this] { check(); });
        }
        verifyMediaVersions(config);
        final.stage = "commit";
        // publish() checks cancellation and sets Committing under the same lock
        // as requestCancel(). No cancellation is accepted beyond this point.
        publish(ExportState::Committing);
        for (size_t i = 0; i < files.size(); ++i) {
            try {
                files[i]->commit();
                final.targets[i].committed = true;
            } catch (const std::exception& error) {
                final.targets[i].error = error.what();
                throw;
            }
        }
        final.state = ExportState::Succeeded;
        final.stage = "complete";
    }

    void run() {
        WorkerScope scope(this);
        ExportResult final;
        final.stage = "prepare";
        for (const auto& t : config.output.targets) {
            final.targets.push_back({t.outputPath});
        }
        if (!final.targets.empty()) {
            final.outputPath = final.targets.front().path;
        }
        try {
            execute(final);
        } catch (const Cancelled&) {
            final.state = ExportState::Cancelled;
        } catch (const EncodingError& e) {
            final.nativeError = e.code;
            failure(final, {final.stage, -1, "", -1, e.code, e.operation, e.inputAcceptance, e.what()});
        } catch (const std::exception& e) {
            failure(
                final, {final.stage, -1, "", -1, 0, NativeOperation::Unknown, InputAcceptance::NotApplicable,
                        e.what()}
            );
        } catch (...) {
            failure(
                final, {final.stage, -1, "", -1, 0, NativeOperation::Unknown, InputAcceptance::NotApplicable,
                        "Unknown export failure"}
            );
        }
        finish(std::move(final));
    }
};

ExportSession::ExportSession(ExportSessionConfig config, ExportCallbacks callbacks) {
    for (auto& track : config.plan.tracks) {
        for (auto& clip : track.clips) {
            if (!clip.fileVersion) {
                clip.fileVersion = media_source::localVersion(clip.sourcePath);
            }
        }
    }
    impl_ = std::make_shared<Impl>(std::move(config), std::move(callbacks));
}

ExportSession::~ExportSession() {
    cancel();
    wait();
}

PreflightReport ExportSession::preflight() const {
    return heisenberg::preflight(impl_->config);
}

std::shared_future<ExportStartResult> ExportSession::start() {
    auto self = impl_;
    std::unique_lock lock(self->mutex);
    if (self->started) {
        throw std::logic_error("ExportSession can only be started once");
    }
    self->started = true;
    self->snapshot.state = ExportState::Preparing;
    auto ready = self->ready.get_future().share();
    try {
        self->joined = scheduleExport(
            {self->snapshot.sessionId, [self] { self->run(); }, [self] { self->requestCancel(); },
             [self] { return self->cancelled.load(); },
             [self](std::string error) { self->startupFailure(std::move(error)); }}
        );
    } catch (const std::exception& e) {
        lock.unlock();
        self->startupFailure(e.what());
    }
    return ready;
}

std::shared_future<ExportResult> ExportSession::completion() const {
    return impl_->completed;
}

bool ExportSession::onWorker() const {
    return worker == impl_.get();
}

void ExportSession::wait() const {
    if (onWorker()) {
        return;
    }
    std::shared_future<void> joined;
    {
        std::lock_guard lock(impl_->mutex);
        if (!impl_->started) {
            return;
        }
        joined = impl_->joined;
    }
    if (joined.valid()) {
        joined.wait();
    } else {
        impl_->completed.wait();
    }
}

bool ExportSession::cancel() {
    if (!impl_->requestCancel()) {
        return false;
    }
    wakeExportScheduler();
    return true;
}

bool ExportSession::pause() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->snapshot.state != ExportState::Running || impl_->pauseRequested) {
        return false;
    }
    impl_->pauseRequested = true;
    return true;
}

bool ExportSession::resume() {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->pauseRequested || impl_->cancelled || impl_->terminal) {
        return false;
    }
    impl_->pauseRequested = false;
    impl_->cv.notify_all();
    return true;
}

bool ExportSession::running() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->started && !impl_->terminal;
}

ExportProgress ExportSession::progress() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->snapshot;
}

ExportResult ExportSession::result() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->result;
}
} // namespace heisenberg
