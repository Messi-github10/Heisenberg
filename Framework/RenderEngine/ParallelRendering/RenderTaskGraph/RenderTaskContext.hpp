#pragma once

#include <RenderEngine/ParallelRendering/WorkPartitioner/WorkPartitioner.hpp>
#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/CommandBuildContext.hpp>
#include <RenderEngine/MultithreadedRendering/DriverThread/FrameSubmission.hpp>

namespace heisenberg::ParallelRendering {

enum class Stage { Prepare, Build, PrepareAndBuild };
using ResolveBindings = std::function<void(std::span<const PreparedLayer>, std::span<CommandBindings>)>;

struct RenderTaskContext {
    mt::FrameId frame;
    mt::Snapshot snapshot;
    std::shared_ptr<const hw::HandleAllocator> resources;
    hw::DriverCapabilities capabilities;
    std::vector<WorkItem> items;
    PartitionPlan plan;
    std::vector<PreparedLayer> prepared;
    std::vector<CommandBindings> bindings;
    std::vector<PartitionResult> results;
    ResolveBindings resolve;
    std::stop_token stop;

    // Called once on the render thread, before any tasks see the arrays.
    void partition(size_t workers, PartitionPolicy policy = {});
};

} // namespace heisenberg::ParallelRendering
