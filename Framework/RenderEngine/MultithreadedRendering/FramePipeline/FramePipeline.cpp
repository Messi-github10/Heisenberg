#include "FramePipeline.hpp"

#include <algorithm>
#include <atomic>
#include <stdexcept>

namespace heisenberg::MultithreadedRendering {

namespace {
std::atomic<uint64_t> nextInstance{1};
}

void RenderFrameContext::fail(std::exception_ptr error) {
    status = FrameStatus::Failed;
    try {
        if (error) {
            std::rethrow_exception(error);
        }
        diagnostics.emplace_back("Frame build or submission failed");
    } catch (const std::exception& e) {
        diagnostics.emplace_back(e.what());
    } catch (...) {
        diagnostics.emplace_back("Unknown frame failure");
    }
}

bool RenderFrameContext::complete() const {
    return published && std::ranges::all_of(submissions, [](const FrameSubmission& batch) {
               return batch.state == BatchState::Completed || batch.state == BatchState::Failed;
           });
}

FramePipeline::FramePipeline(size_t limit) : slots_(limit) {
    if (!limit) {
        throw std::invalid_argument("Zero frame slots");
    }
}

RenderFrameContext& FramePipeline::acquire(FrameRequest request) {
    if (!available()) {
        throw std::length_error("No available frame slot");
    }
    auto free = std::ranges::find_if(slots_, [](const Slot& slot) { return !slot.frame; });
    FrameId id{nextInstance++, size_t(free - slots_.begin()), ++free->generation};
    auto frame = std::make_unique<RenderFrameContext>();
    frame->id = id;
    frame->request = std::move(request);
    frame->started = Clock::now();
    frame->stats.queued = frame->started - frame->request.queued;
    order_.push_back(id);
    free->frame = std::move(frame);
    return *free->frame;
}

RenderFrameContext* FramePipeline::find(FrameId id) {
    if (id.slot >= slots_.size()) {
        return nullptr;
    }
    auto* frame = slots_[id.slot].frame.get();
    return frame && frame->id == id ? frame : nullptr;
}

void FramePipeline::record(FrameSubmission batch) {
    auto* frame = find(batch.frame);
    if (!frame || frame->published || frame->submissions.size() != batch.sequence ||
        (!frame->submissions.empty() && frame->submissions.back().last) || !batch.point.done.valid()) {
        throw std::logic_error("Unexpected frame submission");
    }
    frame->submissions.push_back(std::move(batch));
}

void FramePipeline::update(
    FrameId id,
    size_t sequence,
    BatchState state,
    Clock::time_point time,
    std::exception_ptr error
) {
    auto* frame = find(id);
    if (!frame || sequence >= frame->submissions.size()) {
        return;
    }
    auto& batch = frame->submissions[sequence];
    if (batch.state == BatchState::Completed || batch.state == BatchState::Failed) {
        return;
    }
    if (state == BatchState::Submitted && batch.state == BatchState::Published) {
        batch.submitted = time;
        frame->stats.submission += time - batch.published;
        batch.state = state;
    } else if ((state == BatchState::Failed || state == BatchState::Completed) && batch.point.ready()) {
        try {
            batch.point.wait(); // Already ready. Propagate a backend error even on a stale success event.
        } catch (...) {
            error = std::current_exception();
        }
        batch.state = error ? BatchState::Failed : state;
        if (batch.state == BatchState::Failed) {
            frame->fail(error);
        }
    }
}

void FramePipeline::cancel(FrameId id, FrameStatus reason) {
    if (auto* frame = find(id); frame && frame->status == FrameStatus::Succeeded) {
        frame->status = reason;
        if (frame->job) {
            frame->job->cancel();
        }
    }
}

void FramePipeline::drain(const std::function<void(Delivery)>& deliver) {
    while (!order_.empty()) {
        auto id = order_.front();
        auto& f = *find(id);
        if (!f.complete()) {
            break;
        }
        const auto& s = *f.request.snapshot;
        f.stats.latency = Clock::now() - f.request.queued;
        summary_.add(f.request.source, f.stats);
        FrameCompletion result{
            s.requestId,
            s.generation,
            s.targetFrame,
            f.status,
            id,
            f.status == FrameStatus::Succeeded ? std::move(f.output) : FrameOutput{},
            std::move(f.diagnostics),
            f.stats,
            std::move(f.submissions)
        };
        // Keep this slot occupied across the handoff, including reentrant drain().
        f.published = false;
        std::exception_ptr failure;
        try {
            deliver({std::move(f.request.receive), std::move(result)});
        } catch (...) {
            failure = std::current_exception();
        }
        order_.pop_front();
        slots_[id.slot].frame.reset();
        if (failure) {
            std::rethrow_exception(failure);
        }
    }
}

} // namespace heisenberg::MultithreadedRendering
