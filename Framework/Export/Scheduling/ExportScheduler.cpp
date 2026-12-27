#include "ExportScheduler.hpp"

#include <Execution/ThreadManager/ThreadManager.hpp>

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <list>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace heisenberg {
namespace {
void completeFailure(ExportWork& work, std::string message) noexcept {
    try {
        if (work.fail) {
            work.fail(std::move(message));
        }
    } catch (...) {
    }
    try {
        work.joined.set_value();
    } catch (...) {
    }
}

void completeJoined(ExportWork& work) noexcept {
    try {
        work.joined.set_value();
    } catch (...) {
    }
}

void validate(ExportSchedulerConfig config) {
    if (!config.maxActiveSessions) {
        throw std::invalid_argument("Export scheduler must allow at least one active session");
    }
}
} // namespace

struct ExportScheduler::Impl {
    ExportSchedulerConfig config;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::list<ExportWork> pending, active, done;
    bool closing = false;
    bool stopped = false;
    std::thread owner;
    std::thread::id ownerId;

    explicit Impl(ExportSchedulerConfig initial) : config(initial) {
        validate(initial);
        owner = std::thread([this] { dispatch(); });
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return ownerId != std::thread::id{} || stopped; });
    }

    ~Impl() {
        shutdown();
    }

    void dispatch() noexcept {
        ThreadManager threads;
        {
            std::lock_guard lock(mutex);
            ownerId = std::this_thread::get_id();
        }
        cv.notify_all();
        bool managerStarted = false;
        try {
            threads.startWithApplicationJobs();
            managerStarted = true;
            std::unique_lock lock(mutex);
            for (;;) {
                auto cancelled = std::ranges::find_if(pending, [](const auto& w) {
                    try {
                        return w.stopped && w.stopped();
                    } catch (...) {
                        return true;
                    }
                });
                cv.wait(lock, [&] {
                    const auto it = std::ranges::find_if(pending, [](const auto& w) {
                        try {
                            return w.stopped && w.stopped();
                        } catch (...) {
                            return true;
                        }
                    });
                    return closing || !done.empty() || it != pending.end() ||
                           (!pending.empty() && active.size() < config.maxActiveSessions);
                });
                if (!done.empty()) {
                    auto it = done.begin();
                    const auto id = it->id;
                    auto work = std::move(*it);
                    done.erase(it);
                    lock.unlock();
                    try {
                        threads.stopThread({ThreadRole::Export, id});
                    } catch (...) {
                    }
                    completeJoined(work);
                    lock.lock();
                    continue;
                }
                cancelled = std::ranges::find_if(pending, [](const auto& w) {
                    try {
                        return w.stopped && w.stopped();
                    } catch (...) {
                        return true;
                    }
                });
                if (cancelled != pending.end()) {
                    auto work = std::move(*cancelled);
                    pending.erase(cancelled);
                    lock.unlock();
                    completeFailure(work, {});
                    lock.lock();
                    continue;
                }
                if (closing) {
                    for (auto& work : pending) {
                        try {
                            if (work.wake) {
                                work.wake();
                            }
                        } catch (...) {
                        }
                    }
                    for (auto& work : active) {
                        try {
                            if (work.wake) {
                                work.wake();
                            }
                        } catch (...) {
                        }
                    }
                    if (pending.empty() && active.empty() && done.empty()) {
                        break;
                    }
                    // Closing turns every pending request into a cancellation.
                    if (!pending.empty()) {
                        auto work = std::move(pending.front());
                        pending.pop_front();
                        lock.unlock();
                        completeFailure(work, {});
                        lock.lock();
                    } else {
                        cv.wait(lock, [&] { return !done.empty() || active.empty(); });
                    }
                    continue;
                }
                if (pending.empty() || active.size() >= config.maxActiveSessions) {
                    continue;
                }
                auto it = pending.begin();
                active.splice(active.end(), pending, it);
                auto activeIt = it;
                try {
                    threads.startThread(
                        {ThreadRole::Export, it->id}, "ExportThread",
                        {[it](std::stop_token) { it->execute(); }, it->wake,
                         [this, activeIt] {
                             std::lock_guard guard(mutex);
                             done.splice(done.end(), active, activeIt);
                             cv.notify_all();
                         }}
                    );
                } catch (const std::exception& e) {
                    auto work = std::move(*it);
                    active.erase(it);
                    lock.unlock();
                    completeFailure(work, e.what());
                    lock.lock();
                } catch (...) {
                    auto work = std::move(*it);
                    active.erase(it);
                    lock.unlock();
                    completeFailure(work, "Unknown export thread startup failure");
                    lock.lock();
                }
            }
            lock.unlock();
            if (managerStarted) {
                try {
                    threads.shutdown();
                } catch (...) {
                }
            }
        } catch (...) {
            std::list<ExportWork> abandoned;
            {
                std::lock_guard lock(mutex);
                closing = true;
                abandoned.splice(abandoned.end(), pending);
                abandoned.splice(abandoned.end(), done);
                // active callbacks may still require joins; waking is best effort.
                for (auto& work : active) {
                    try {
                        if (work.wake) {
                            work.wake();
                        }
                    } catch (...) {
                    }
                }
            }
            for (auto& work : abandoned) {
                completeFailure(work, "Export scheduler failed");
            }
            if (managerStarted) {
                try {
                    threads.shutdown();
                } catch (...) {
                }
            }
        }
        {
            std::lock_guard lock(mutex);
            stopped = true;
        }
        cv.notify_all();
    }

    void shutdown() {
        {
            std::lock_guard lock(mutex);
            if (stopped) {
                if (owner.joinable() && owner.get_id() != std::this_thread::get_id()) {
                    owner.join();
                }
                return;
            }
            closing = true;
        }
        cv.notify_all();
        if (owner.joinable() && owner.get_id() != std::this_thread::get_id()) {
            owner.join();
        }
    }
};

ExportScheduler::ExportScheduler(ExportSchedulerConfig config) : impl_(std::make_unique<Impl>(config)) {}

ExportScheduler::~ExportScheduler() = default;

std::shared_future<void> ExportScheduler::schedule(ExportWork work) {
    auto joined = work.joined.get_future().share();
    std::unique_lock lock(impl_->mutex);
    if (impl_->closing || impl_->stopped) {
        throw std::runtime_error("Export scheduler is shutting down");
    }
    if (impl_->config.admission == ExportAdmissionPolicy::RejectWhenBusy &&
        impl_->active.size() >= impl_->config.maxActiveSessions) {
        throw std::runtime_error("Export scheduler is busy (admission rejected)");
    }
    if (impl_->pending.size() >= impl_->config.maxQueuedSessions) {
        throw std::runtime_error("Export scheduler queue is full (admission rejected)");
    }
    impl_->pending.push_back(std::move(work));
    lock.unlock();
    impl_->cv.notify_all();
    return joined;
}

void ExportScheduler::wake() {
    impl_->cv.notify_all();
}

void ExportScheduler::configure(ExportSchedulerConfig config) {
    validate(config);
    std::lock_guard lock(impl_->mutex);
    if (!impl_->active.empty() || !impl_->pending.empty() || !impl_->done.empty()) {
        throw std::logic_error("Cannot configure a busy export scheduler");
    }
    if (impl_->closing || impl_->stopped) {
        throw std::logic_error("Cannot configure a stopped export scheduler");
    }
    impl_->config = config;
    impl_->cv.notify_all();
}

ExportSchedulerReport ExportScheduler::report() const {
    std::lock_guard lock(impl_->mutex);
    return {impl_->config, impl_->active.size(), impl_->pending.size(), impl_->closing};
}

void ExportScheduler::shutdown() {
    impl_->shutdown();
}

namespace {
ExportScheduler& applicationScheduler() {
    static ExportScheduler scheduler;
    return scheduler;
}
} // namespace

void configureExportScheduler(ExportSchedulerConfig config) {
    applicationScheduler().configure(config);
}

ExportSchedulerConfig exportSchedulerConfiguration() {
    return applicationScheduler().report().configuration;
}

ExportSchedulerReport exportSchedulerReport() {
    return applicationScheduler().report();
}

std::shared_future<void> scheduleExport(ExportWork work) {
    return applicationScheduler().schedule(std::move(work));
}

void wakeExportScheduler() {
    applicationScheduler().wake();
}
} // namespace heisenberg
