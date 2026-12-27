#pragma once

#include "RenderFrameContext.hpp"

#include <deque>

namespace heisenberg::MultithreadedRendering {

class FramePipeline {
  public:
    explicit FramePipeline(size_t maxInFlight);

    bool available() const {
        return order_.size() < slots_.size();
    }

    bool empty() const {
        return order_.empty();
    }

    RenderFrameContext& acquire(FrameRequest);
    RenderFrameContext* find(FrameId);

    const std::deque<FrameId>& order() const {
        return order_;
    }

    void record(FrameSubmission);
    void update(FrameId, size_t sequence, BatchState, Clock::time_point, std::exception_ptr error = {});
    void cancel(FrameId, FrameStatus reason = FrameStatus::Cancelled);
    // Drain in launch order. Hand off output ownership before reusing the slot.
    void drain(const std::function<void(Delivery)>& deliver);

    const FrameStatisticsSummary& statistics() const {
        return summary_;
    }

  private:
    struct Slot {
        uint64_t generation = 0;
        std::unique_ptr<RenderFrameContext> frame;
    };

    std::vector<Slot> slots_;
    std::deque<FrameId> order_;
    FrameStatisticsSummary summary_;
};

} // namespace heisenberg::MultithreadedRendering
