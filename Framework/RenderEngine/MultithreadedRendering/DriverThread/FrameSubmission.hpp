#pragma once

#include <RenderEngine/MultithreadedRendering/FramePipeline/FrameStatistics.hpp>
#include <Resources/Interface/Synchronization.hpp>

namespace heisenberg::MultithreadedRendering {

namespace hw = heisenberg::RenderHardwareInterface;

struct FrameId {
    uint64_t instance = 0;
    size_t slot = 0;
    uint64_t generation = 0;
    bool operator==(const FrameId&) const = default;
};

enum class BatchState { Published, Submitted, Completed, Failed };

struct FrameSubmission {
    FrameId frame;
    size_t sequence;
    bool last;
    hw::Completion point;
    Clock::time_point published;
    BatchState state = BatchState::Published;
    std::optional<Clock::time_point> submitted;
};

} // namespace heisenberg::MultithreadedRendering
