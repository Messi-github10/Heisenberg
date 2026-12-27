#pragma once

#include "ThreadEntry.hpp"

#include <exception>
#include <mutex>
#include <thread>

namespace heisenberg {

enum class ThreadState { Idle, Running, Stopping, Exited, Failed };

struct ThreadStatus {
    std::thread::id id;
    ThreadState state = ThreadState::Idle;
    std::exception_ptr error;
};

class DedicatedThread {
  public:
    explicit DedicatedThread(ThreadEntry entry);
    ~DedicatedThread();

    // Single-use. Only the external owner starts and joins.
    void start();
    void requestStop();
    void wake();
    void join();
    bool isCurrentThread() const;
    ThreadStatus status() const;

  private:
    void execute(std::stop_token token);
    void recordFailure();

    ThreadEntry entry_;
    mutable std::mutex mutex_;
    ThreadStatus status_;
    std::stop_source stop_;
    std::jthread thread_;
};

} // namespace heisenberg
