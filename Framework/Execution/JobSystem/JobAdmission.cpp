#include "JobAdmission.hpp"

#include <algorithm>
#include <stdexcept>

namespace heisenberg {

JobAdmission::JobAdmission(tf::Executor& executor, JobSystemConfig config)
    : executor_(executor), config_(config),
      limits_{config.previewLimit, config.exportLimit, config.backgroundLimit} {
    if (std::ranges::find(limits_, 0u) != limits_.end()) {
        throw std::invalid_argument("Job concurrency limits must be positive");
    }
}

bool JobAdmission::available(JobCategory category) const {
    const auto i = static_cast<unsigned>(category);
    return active_[i] < limits_[i];
}

JobHandle JobAdmission::submit(JobSubmission submission) {
    if (static_cast<unsigned>(submission.category) >= limits_.size() ||
        bool(submission.post) != bool(submission.onComplete)) {
        throw std::invalid_argument("Invalid job category or incomplete callback pair");
    }

    auto batch = std::make_shared<Batch>(std::move(submission));
    batch->state->cancel = [owner = weak_from_this(), weak = std::weak_ptr(batch)] {
        auto admission = owner.lock();
        auto job = weak.lock();
        return admission && job && admission->cancel(job);
    };
    JobHandle handle(batch->state);
    {
        std::lock_guard lock(mutex_);
        ++outstanding_;
        if (accepting_) {
            if (available(batch->job.category)) {
                launch(batch);
                return handle;
            }
            if (waiting_.size() < config_.queueCapacity) {
                waiting_.push_back(batch);
                return handle;
            }
        }
        batch->state->status = JobStatus::Rejected;
    }
    publish(batch);
    return handle;
}

void JobAdmission::launch(const BatchPtr& batch) {
    ++active_[static_cast<unsigned>(batch->job.category)];
    batch->state->status = JobStatus::Running;
    executor_.silent_async([this, batch] { execute(batch); });
}

void JobAdmission::execute(const BatchPtr& batch) {
    std::exception_ptr error;
    try {
        // corun lets the worker execute ready nodes and propagates graph failures.
        if (!batch->job.stopToken().stop_requested()) {
            executor_.corun(batch->job.graph);
        }
    } catch (...) {
        error = std::current_exception();
    }

    {
        std::lock_guard lock(mutex_);
        batch->state->status = error               ? JobStatus::Failed
                               : batch->cancelling ? JobStatus::Cancelled
                                                   : JobStatus::Succeeded;
        --active_[static_cast<unsigned>(batch->job.category)];
        // Only this category gained a slot. Preserve FIFO within each category.
        auto next = std::ranges::find_if(waiting_, [&](const BatchPtr& other) {
            return other->job.category == batch->job.category;
        });
        if (next != waiting_.end()) {
            launch(*next);
            waiting_.erase(next);
        }
    }
    publish(batch, error);
}

bool JobAdmission::cancel(const BatchPtr& batch) {
    bool queued;
    {
        std::lock_guard lock(mutex_);
        const auto status = batch->state->status.load();
        queued = status == JobStatus::Queued;
        if (batch->cancelling || (!queued && status != JobStatus::Running)) {
            return false;
        }
        batch->cancelling = true;
        if (queued) {
            std::erase(waiting_, batch);
            batch->state->status = JobStatus::Cancelled;
        }
    }
    batch->job.stop_.request_stop();
    if (queued) {
        publish(batch);
    }
    return true;
}

void JobAdmission::publish(const BatchPtr& batch, std::exception_ptr error) {
    JobResult result{batch->state->status.load(), batch->job.output, error};
    batch->state->promise.set_value(result);
    if (batch->job.post) {
        try {
            batch->job.post([callback = std::move(batch->job.onComplete), result] { callback(result); });
        } catch (...) {
            // A broken dispatcher cannot invalidate the result or strand drain().
        }
    }
    std::lock_guard lock(mutex_);
    if (--outstanding_ == 0) {
        drained_.notify_all();
    }
}

void JobAdmission::stopAccepting() {
    std::lock_guard lock(mutex_);
    accepting_ = false;
}

void JobAdmission::drain() {
    std::unique_lock lock(mutex_);
    drained_.wait(lock, [this] { return outstanding_ == 0; });
}

} // namespace heisenberg
