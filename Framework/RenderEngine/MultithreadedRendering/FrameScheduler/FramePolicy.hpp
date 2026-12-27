#pragma once

#include "FrameRequest.hpp"

namespace heisenberg::MultithreadedRendering {

struct FramePolicy {
    MediaTime lateTolerance = std::chrono::milliseconds(40);
    static bool preview(FrameSource);
    static bool replaces(const FrameRequest& next, const FrameRequest& previous);
    bool expired(const FrameRequest&, uint64_t generation, MediaTime now) const;
    bool eligible(const FrameRequest&, MediaTime now) const;
};

} // namespace heisenberg::MultithreadedRendering
