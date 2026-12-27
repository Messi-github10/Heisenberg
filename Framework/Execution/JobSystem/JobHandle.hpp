#pragma once

#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <memory>

namespace heisenberg {

enum class JobStatus { Queued, Running, Succeeded, Cancelled, Failed, Rejected };

struct JobResult {
    JobStatus status;
    std::shared_ptr<void> output;
    std::exception_ptr error;
};

class JobHandle {
  public:
    JobStatus status() const;
    bool cancel() const;
    // Blocking access for external threads only. Inspect error on failure.
    JobResult get() const;

    bool waitFor(std::chrono::milliseconds timeout) const {
        return state_->result.wait_for(timeout) == std::future_status::ready;
    }

  private:
    friend class JobAdmission;

    struct State {
        std::atomic<JobStatus> status{JobStatus::Queued};
        std::promise<JobResult> promise;
        std::shared_future<JobResult> result = promise.get_future().share();
        std::function<bool()> cancel;
    };

    explicit JobHandle(std::shared_ptr<State> state);
    std::shared_ptr<State> state_;
};

} // namespace heisenberg
