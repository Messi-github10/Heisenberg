#pragma once

#include "JobSubmission.hpp"

#include <array>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace heisenberg {

// The admission lock serializes queue membership, slot accounting and terminal
// transitions. Never invoke user code (including stop callbacks) under this lock.
class JobAdmission : public std::enable_shared_from_this<JobAdmission> {
  public:
    JobAdmission(tf::Executor& executor, JobSystemConfig config);
    JobHandle submit(JobSubmission submission);
    void stopAccepting();
    void drain();

  private:
    struct Batch {
        explicit Batch(JobSubmission&& submission) : job(std::move(submission)) {}

        JobSubmission job;
        std::shared_ptr<JobHandle::State> state = std::make_shared<JobHandle::State>();
        bool cancelling = false;
    };

    using BatchPtr = std::shared_ptr<Batch>;

    bool available(JobCategory category) const;
    void launch(const BatchPtr& batch);
    void execute(const BatchPtr& batch);
    bool cancel(const BatchPtr& batch);
    void publish(const BatchPtr& batch, std::exception_ptr error = {});

    tf::Executor& executor_;
    const JobSystemConfig config_;
    const std::array<unsigned, 3> limits_;
    std::array<unsigned, 3> active_{};
    std::mutex mutex_;
    std::condition_variable drained_;
    std::deque<BatchPtr> waiting_;
    std::size_t outstanding_ = 0;
    bool accepting_ = true;
};

} // namespace heisenberg
