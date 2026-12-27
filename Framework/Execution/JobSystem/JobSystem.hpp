#pragma once

#include "JobSubmission.hpp"

namespace heisenberg {

class JobAdmission;

class JobSystem {
  public:
    // Process-wide admission for render preparation, preview and export.
    static JobSystem& application();
    bool onWorker();
    explicit JobSystem(JobSystemConfig config);
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    JobHandle submit(JobSubmission submission);
    void stopAccepting();
    // External thread only. Completes after callbacks are posted to owner queues.
    void drain();
    unsigned workerCount() const;

  private:
    tf::Executor executor_;
    std::shared_ptr<JobAdmission> admission_;
};

} // namespace heisenberg
