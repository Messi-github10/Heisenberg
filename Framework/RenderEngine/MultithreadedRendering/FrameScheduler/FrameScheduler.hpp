#pragma once

#include "FramePolicy.hpp"

#include <deque>
#include <map>

namespace heisenberg::MultithreadedRendering {

class FrameScheduler {
  public:
    explicit FrameScheduler(size_t capacity, FramePolicy policy = {});
    Admission submit(FrameRequest);
    std::optional<FrameRequest> next();
    bool cancel(uint64_t requestId);
    void advance(uint64_t generation, MediaTime now);
    void stop();
    // Keep active requests revocable through asynchronous build and GPU completion.
    FrameStatus status(uint64_t requestId) const;
    void finish(uint64_t requestId);
    std::vector<Delivery> takeDropped();

    bool empty() const {
        return pending_.empty() && active_.empty();
    }

  private:
    struct Active {
        FrameRequest request;
        FrameStatus status = FrameStatus::Succeeded;
    };
    template <class Predicate> void discard(Predicate, FrameStatus);
    void drop(FrameRequest&, FrameStatus);
    size_t capacity_;
    FramePolicy policy_;
    bool accepting_ = true;
    std::optional<uint64_t> generation_;
    MediaTime now_{};
    std::deque<FrameRequest> pending_;
    std::map<uint64_t, Active> active_;
    std::vector<Delivery> dropped_;
};

} // namespace heisenberg::MultithreadedRendering
