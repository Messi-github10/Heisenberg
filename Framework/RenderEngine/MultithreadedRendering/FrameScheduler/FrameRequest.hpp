#pragma once

#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshot.hpp>
#include <RenderEngine/MultithreadedRendering/FramePipeline/FrameCompletion.hpp>

namespace heisenberg::MultithreadedRendering {

using MediaTime = std::chrono::microseconds;

struct FrameRequest {
    Snapshot snapshot;
    Receiver receive;
    FrameSource source = FrameSource::Refresh;
    uint64_t target = 0;
    MediaTime presentation{};
    bool mergeable = true;
    Clock::time_point queued{};
};

enum class Admission { Accepted, Full, Stopped, Duplicate };

struct Delivery {
    Receiver receive;
    FrameCompletion result;
};

} // namespace heisenberg::MultithreadedRendering
