#include "JobSystem.hpp"
#include "JobAdmission.hpp"

#include <stdexcept>

namespace heisenberg {

JobSystem& JobSystem::application() {
    static JobSystem system({2, 16, 2, 1, 1});
    return system;
}

bool JobSystem::onWorker() {
    return executor_.this_worker() != nullptr;
}

JobSystem::JobSystem(JobSystemConfig config)
    : executor_(config.workers ? config.workers : throw std::invalid_argument("Zero workers")),
      admission_(std::make_shared<JobAdmission>(executor_, config)) {}

JobSystem::~JobSystem() {
    stopAccepting();
    drain();
}

JobHandle JobSystem::submit(JobSubmission submission) {
    return admission_->submit(std::move(submission));
}

void JobSystem::stopAccepting() {
    admission_->stopAccepting();
}

void JobSystem::drain() {
    if (executor_.this_worker()) {
        throw std::logic_error("Cannot drain from a worker");
    }
    admission_->drain();
    executor_.wait_for_all();
}

unsigned JobSystem::workerCount() const {
    return static_cast<unsigned>(executor_.num_workers());
}

} // namespace heisenberg
