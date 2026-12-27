#include "DedicatedThread.hpp"

#include <stdexcept>
#include <utility>

namespace heisenberg {

DedicatedThread::DedicatedThread(ThreadEntry entry) : entry_(std::move(entry)) {
    if (!entry_.run) {
        throw std::invalid_argument("Missing thread entry");
    }
}

DedicatedThread::~DedicatedThread() {
    requestStop();
    join();
}

void DedicatedThread::start() {
    std::lock_guard lock(mutex_);
    if (status_.state != ThreadState::Idle) {
        throw std::logic_error("Thread already started");
    }
    thread_ = std::jthread([this](std::stop_token token) { execute(token); });
    stop_ = thread_.get_stop_source();
    status_ = {thread_.get_id(), ThreadState::Running, {}};
}

void DedicatedThread::execute(std::stop_token token) {
    // Wait until start() has published the ID and stop source.
    {
        std::lock_guard lock(mutex_);
    }
    try {
        entry_.run(token);
    } catch (...) {
        recordFailure();
    }
    try {
        if (entry_.cleanup) {
            entry_.cleanup();
        }
    } catch (...) {
        recordFailure();
    }
    std::lock_guard lock(mutex_);
    status_.state = status_.error ? ThreadState::Failed : ThreadState::Exited;
}

void DedicatedThread::recordFailure() {
    std::lock_guard lock(mutex_);
    if (!status_.error) {
        status_.error = std::current_exception();
    }
    if (status_.state == ThreadState::Exited) {
        status_.state = ThreadState::Failed;
    }
}

void DedicatedThread::requestStop() {
    {
        std::lock_guard lock(mutex_);
        if (status_.state != ThreadState::Running) {
            return;
        }
        status_.state = ThreadState::Stopping;
    }
    stop_.request_stop();
    wake();
}

void DedicatedThread::wake() {
    try {
        if (entry_.wake) {
            entry_.wake();
        }
    } catch (...) {
        recordFailure();
    }
}

void DedicatedThread::join() {
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool DedicatedThread::isCurrentThread() const {
    const auto s = status();
    return (s.state == ThreadState::Running || s.state == ThreadState::Stopping) &&
           s.id == std::this_thread::get_id();
}

ThreadStatus DedicatedThread::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

} // namespace heisenberg
