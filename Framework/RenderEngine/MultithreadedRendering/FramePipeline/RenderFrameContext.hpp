#pragma once

#include <RenderEngine/MultithreadedRendering/FrameScheduler/FrameRequest.hpp>
#include <RenderEngine/RenderCommandSystem/CommandList/CommandList.hpp>
#include <Execution/JobSystem/JobHandle.hpp>
#include <RenderEngine/RenderGraph/GraphExecutor/GraphExecutor.hpp>
#include <RenderEngine/ParallelRendering/WorkPartitioner/PartitionPolicy.hpp>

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
    std::shared_ptr<heisenberg::RenderGraph::GraphResources> graphResources;
    using GraphFactory =
        std::function<RenderGraph::GraphRequest(std::span<const ParallelRendering::PreparedLayer>)>;
    GraphFactory planGraph;
    ParallelRendering::PartitionPolicy graphPolicy;
    std::optional<JobHandle> job;
    bool built = false, published = false;
    std::vector<FrameSubmission> submissions;
    FrameStatus status = FrameStatus::Succeeded;
    std::vector<std::string> diagnostics;
    void fail(std::exception_ptr);
    bool complete() const;
};

} // namespace heisenberg::MultithreadedRendering
