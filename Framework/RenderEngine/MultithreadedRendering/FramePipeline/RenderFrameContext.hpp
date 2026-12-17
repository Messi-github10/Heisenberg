#pragma once
#include "../FrameScheduler/FrameRequest.hpp"
#include <RenderEngine/RenderCommandSystem/CommandList/CommandList.hpp>
#include <ThreadSystem/JobSystem/JobHandle.hpp>

namespace heisenberg::MultithreadedRendering {

namespace rc = heisenberg::RenderCommandSystem;

struct BuiltPass {
    uint64_t pass;
    std::vector<rc::CommandList> lists;
};

struct BuiltBatch {
    std::vector<hw::Upload> uploads;
    std::vector<BuiltPass> passes;
    std::vector<hw::Readback> readbacks;
};

struct RenderFrameContext {
    FrameId id;
    FrameRequest request;
    Clock::time_point started;
    FrameStatistics stats;
    std::vector<BuiltBatch> commands;
    FrameOutput output;
    std::optional<JobHandle> job;
    bool built = false, published = false;
    std::vector<FrameSubmission> submissions;
    FrameStatus status = FrameStatus::Succeeded;
    std::vector<std::string> diagnostics;
    void fail(std::exception_ptr);
    bool complete() const;
};

} // namespace heisenberg::MultithreadedRendering
