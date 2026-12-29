#pragma once

#include <RenderEngine/RenderRequest.hpp>

namespace heisenberg::MultithreadedRendering {

struct SnapshotLayer {
    std::shared_ptr<const VideoFrame> frame;
    std::string trackId, clipId;
    int64_t clipLocalFrame;
    double opacity;
    std::vector<TemporalPicture> temporal;
    std::shared_ptr<const VideoFrame> nextFrame;
    double nextWeight = 0;
};

struct RenderSnapshot {
    uint64_t requestId, generation;
    int64_t targetFrame, clipLocalFrame;
    std::shared_ptr<const CompositionPlan> plan;
    std::shared_ptr<const VideoFrame> source;
    std::vector<SnapshotLayer> layers;
    TimelineSettings settings;
    std::string clipId, inputColorSpace, sourceId;
    bool sourceMode, blank, strict;
    unsigned previewDivisor = 1;
};

using Snapshot = std::shared_ptr<const RenderSnapshot>;

} // namespace heisenberg::MultithreadedRendering
