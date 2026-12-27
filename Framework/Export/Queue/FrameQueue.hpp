#pragma once

#include <optional>
#include <stop_token>

#include <Execution/JobSystem/JobSystem.hpp>

#include <deque>
#include <stdexcept>

namespace heisenberg {
// One slot covers native encoder surfaces, any requested CPU conversions and
// their completion. Slots remain occupied through consumer acknowledgement.
template <class Batch> class FrameQueue {
    struct Slot {
        std::shared_ptr<Batch> data;
        std::optional<JobHandle> job;
    };

    std::deque<Slot> slots_;
    size_t limit_;

  public:
    explicit FrameQueue(size_t limit) : limit_(limit) {}

    ~FrameQueue() {
        for (auto& slot : slots_) {
            if (slot.job) {
                slot.job->cancel();
            }
        }
        for (auto& slot : slots_) {
            if (slot.job) {
                slot.job->get();
            }
        }
    }

    size_t size() const {
        return slots_.size();
    }

    bool full() const {
        return size() >= limit_;
    }

    void submitReady(std::shared_ptr<Batch> batch) {
        if (full()) {
            throw std::logic_error("Export window full");
        }
        slots_.push_back({std::move(batch), std::nullopt});
    }

    template <class Prepare> void submit(std::shared_ptr<Batch> batch, Prepare prepare) {
        if (full()) {
            throw std::logic_error("Export window full");
        }
        auto& slot = slots_.emplace_back(Slot{batch});
        if (limit_ == 1) {
            prepare(*batch);
            return;
        }
        JobSubmission task;
        task.category = JobCategory::Export;
        task.graph.emplace([batch, prepare = std::move(prepare), token = task.stopToken()]() mutable {
            if (!token.stop_requested()) {
                prepare(*batch);
            }
        });
        slot.job = JobSystem::application().submit(std::move(task));
    }

    const Batch& front() const {
        return *slots_.front().data;
    }

    const Batch& receive(std::stop_token stop) const {
        const auto& slot = slots_.front();
        if (slot.job) {
            std::stop_callback wake(stop, [&] { slot.job->cancel(); });
            auto result = slot.job->get();
            if (result.error) {
                std::rethrow_exception(result.error);
            }
            if (result.status != JobStatus::Succeeded) {
                throw std::runtime_error("Export conversion job rejected or cancelled");
            }
        }
        return *slot.data;
    }

    void acknowledge() {
        slots_.pop_front();
    }
};
} // namespace heisenberg
