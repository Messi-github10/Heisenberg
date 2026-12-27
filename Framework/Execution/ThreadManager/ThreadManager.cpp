#include "ThreadManager.hpp"

#include <Execution/JobSystem/JobSystem.hpp>

#include <stdexcept>

namespace heisenberg {

ThreadManager::ThreadManager() = default;

ThreadManager::~ThreadManager() {
    shutdown();
}

void ThreadManager::start(ThreadConfig threads, JobSystemConfig jobs) {
    if (jobs_) {
        throw std::logic_error("Thread manager already started");
    }
    jobs.workers = threads.workerCount();
    ownedJobs_ = std::make_unique<JobSystem>(jobs);
    jobs_ = ownedJobs_.get();
}

void ThreadManager::startWithApplicationJobs() {
    if (jobs_) {
        throw std::logic_error("Thread manager already started");
    }
    jobs_ = &JobSystem::application();
}

JobSystem& ThreadManager::jobs() const {
    if (!jobs_) {
        throw std::logic_error("Thread manager is not running");
    }
    return *jobs_;
}

DedicatedThread& ThreadManager::startThread(ThreadKey key, std::string name, ThreadEntry entry) {
    if (!jobs_ || stopping_) {
        throw std::logic_error("Thread manager is not accepting threads");
    }
    return registry_.start(key, std::move(name), std::move(entry));
}

ThreadStatus ThreadManager::stopThread(ThreadKey key) {
    return registry_.stop(key);
}

std::vector<ThreadSnapshot> ThreadManager::snapshot() const {
    return registry_.snapshot();
}

std::vector<ThreadSnapshot> ThreadManager::shutdown(std::function<void()> cancelObsolete) {
    if (!jobs_ || stopping_) {
        return {};
    }
    stopping_ = true;
    if (ownedJobs_) {
        jobs_->stopAccepting();
    }
    std::exception_ptr failure;
    try {
        if (cancelObsolete) {
            cancelObsolete();
        }
    } catch (...) {
        failure = std::current_exception();
    }
    if (ownedJobs_) {
        jobs_->drain();
    }
    std::vector<ThreadSnapshot> failures;
    registry_.stopGroup(false, failures);
    registry_.stopGroup(true, failures);
    jobs_ = nullptr;
    ownedJobs_.reset();
    stopping_ = false;
    if (failure) {
        std::rethrow_exception(failure);
    }
    return failures;
}

} // namespace heisenberg
