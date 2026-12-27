#include "FrameScheduler.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace heisenberg::MultithreadedRendering {

FrameScheduler::FrameScheduler(size_t limit, FramePolicy policy) : capacity_(limit), policy_(policy) {
    if (!limit || policy.lateTolerance.count() < 0) {
        throw std::invalid_argument("Invalid frame limits");
    }
}

void FrameScheduler::drop(FrameRequest& r, FrameStatus status) {
    const auto& s = *r.snapshot;
    FrameCompletion result{s.requestId, s.generation, s.targetFrame, status};
    result.statistics.latency = result.statistics.queued = Clock::now() - r.queued;
    dropped_.push_back({std::move(r.receive), std::move(result)});
}

template <class Predicate> void FrameScheduler::discard(Predicate match, FrameStatus status) {
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (!match(*it)) {
            ++it;
            continue;
        }
        drop(*it, status);
        it = pending_.erase(it);
    }
    for (auto& [id, active] : active_) {
        if (active.status == FrameStatus::Succeeded && match(active.request)) {
            active.status = status;
        }
    }
}

Admission FrameScheduler::submit(FrameRequest r) {
    if (!accepting_) {
        return Admission::Stopped;
    }
    if (!r.snapshot || !r.receive || r.presentation.count() < 0) {
        throw std::invalid_argument("Invalid frame request");
    }
    auto id = r.snapshot->requestId;
    if (active_.contains(id) ||
        std::ranges::any_of(pending_, [=](auto& p) { return p.snapshot->requestId == id; })) {
        return Admission::Duplicate;
    }

    r.queued = Clock::now();
    if (FramePolicy::preview(r.source) && !generation_) {
        generation_ = r.snapshot->generation;
    }
    if (policy_.expired(r, generation_.value_or(0), now_)) {
        drop(r, FrameStatus::Expired);
        return Admission::Accepted;
    }
    auto replaced = [&](const FrameRequest& p) { return FramePolicy::replaces(r, p); };
    if (pending_.size() >= capacity_ && !std::ranges::any_of(pending_, replaced)) {
        return Admission::Full;
    }
    discard(replaced, FrameStatus::Expired);
    pending_.push_back(std::move(r));
    return Admission::Accepted;
}

std::optional<FrameRequest> FrameScheduler::next() {
    auto it = std::ranges::find_if(pending_, [&](const FrameRequest& p) {
        return p.source != FrameSource::Cache && policy_.eligible(p, now_);
    });
    if (it == pending_.end()) {
        it = std::ranges::find(pending_, FrameSource::Cache, &FrameRequest::source);
    }
    if (it == pending_.end()) {
        return {};
    }
    auto r = std::move(*it);
    pending_.erase(it);
    auto& active = active_[r.snapshot->requestId].request;
    active = {r.snapshot, {}, r.source, r.target, r.presentation, r.mergeable, r.queued};
    return r;
}

void FrameScheduler::advance(uint64_t generation, MediaTime now) {
    if (now.count() < 0) {
        throw std::invalid_argument("Negative playback clock");
    }
    generation_ = generation;
    now_ = now;
    discard([&](const auto& r) { return policy_.expired(r, generation, now); }, FrameStatus::Expired);
}

bool FrameScheduler::cancel(uint64_t id) {
    bool found = false;
    discard(
        [&](const FrameRequest& r) {
            if (r.snapshot->requestId != id) {
                return false;
            }
            found = true;
            return true;
        },
        FrameStatus::Cancelled
    );
    return found;
}

void FrameScheduler::stop() {
    accepting_ = false;
    discard([](const auto& r) { return r.source != FrameSource::Export; }, FrameStatus::Cancelled);
}

FrameStatus FrameScheduler::status(uint64_t id) const {
    return active_.at(id).status;
}

void FrameScheduler::finish(uint64_t id) {
    active_.erase(id);
}

std::vector<Delivery> FrameScheduler::takeDropped() {
    return std::exchange(dropped_, {});
}

} // namespace heisenberg::MultithreadedRendering
