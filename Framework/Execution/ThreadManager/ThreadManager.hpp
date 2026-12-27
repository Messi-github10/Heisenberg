#pragma once

#include "ThreadRegistry.hpp"

#include <Execution/JobSystem/JobSystemConfig.hpp>
#include <Execution/ThreadConfig/ThreadConfig.hpp>

namespace heisenberg {

class JobSystem;

// Application-owned. Serialize lifecycle operations on the owner thread.
// Workers and dedicated threads may submit via the shared jobs() reference
// until they exit. snapshot() is safe from any thread.
class ThreadManager {
  public:
    ThreadManager();
    ~ThreadManager();

    // ThreadConfig supplies the worker count, jobs supplies admission limits.
    void start(ThreadConfig threads = {}, JobSystemConfig jobs = {});
    void startWithApplicationJobs();
    JobSystem& jobs() const;
    // Reference remains valid until stopThread(key) or shutdown().
    DedicatedThread& startThread(ThreadKey key, std::string name, ThreadEntry entry);
    ThreadStatus stopThread(ThreadKey key);
    std::vector<ThreadSnapshot> snapshot() const;

    // Cancel obsolete handles after admission closes. Drivers must drain commands
    // and wait for GPU completion in their own stop path before cleanup.
    // Returns failures from threads still registered at shutdown.
    std::vector<ThreadSnapshot> shutdown(std::function<void()> cancelObsolete = {});

  private:
    std::unique_ptr<JobSystem> ownedJobs_;
    JobSystem* jobs_ = nullptr;
    ThreadRegistry registry_;
    bool stopping_ = false;
};

} // namespace heisenberg
