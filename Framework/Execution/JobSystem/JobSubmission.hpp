#pragma once

#include "JobHandle.hpp"
#include "JobSystemConfig.hpp"

#include <stop_token>

#include <taskflow/taskflow.hpp>

namespace heisenberg {

struct JobSubmission {
    JobCategory category = JobCategory::Preview;
    tf::Taskflow graph;
    std::shared_ptr<const void> input;
    std::shared_ptr<void> output;

    // Capture stopToken() by value in long-running tasks and check at safe points.
    std::stop_token stopToken() const {
        return stop_.get_token();
    }

    // Provide both functions or neither. post must enqueue without blocking.
    // The owner must service its queue through shutdown, including rejected results.
    std::function<void(std::function<void()>)> post;
    std::function<void(JobResult)> onComplete;

  private:
    friend class JobAdmission;
    std::stop_source stop_;
};

} // namespace heisenberg
