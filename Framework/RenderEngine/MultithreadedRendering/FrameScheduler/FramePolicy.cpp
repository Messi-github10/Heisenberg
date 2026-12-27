#include "FramePolicy.hpp"

namespace heisenberg::MultithreadedRendering {

bool FramePolicy::preview(FrameSource s) {
    return s == FrameSource::Playback || s == FrameSource::Scrub || s == FrameSource::Refresh;
}

bool FramePolicy::replaces(const FrameRequest& next, const FrameRequest& previous) {
    if (!next.mergeable || !previous.mergeable || next.target != previous.target ||
        !preview(previous.source) || next.snapshot->generation != previous.snapshot->generation) {
        return false;
    }
    if (next.source == FrameSource::Scrub) {
        return true;
    }
    if (next.source == FrameSource::Refresh) {
        return previous.source == FrameSource::Refresh;
    }
    return next.source == FrameSource::Playback && previous.source == FrameSource::Playback &&
           next.presentation == previous.presentation;
}

bool FramePolicy::expired(const FrameRequest& r, uint64_t generation, MediaTime now) const {
    if (!preview(r.source)) {
        return false;
    }
    if (r.snapshot->generation != generation) {
        return true;
    }
    return r.source == FrameSource::Playback && now > r.presentation && now - r.presentation > lateTolerance;
}

bool FramePolicy::eligible(const FrameRequest& r, MediaTime now) const {
    return r.source != FrameSource::Playback || r.presentation <= now;
}

} // namespace heisenberg::MultithreadedRendering
