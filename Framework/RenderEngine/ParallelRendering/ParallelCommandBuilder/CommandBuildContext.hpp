#pragma once

#include <RenderEngine/ParallelRendering/WorkPartitioner/WorkPartition.hpp>
#include <RenderEngine/ParallelRendering/ParallelPreparation/PreparedLayer.hpp>
#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshot.hpp>
#include <RenderEngine/RenderCommandSystem/CommandBuilder/CommandBuilder.hpp>

#include <stop_token>

namespace heisenberg::ParallelRendering {

namespace mt = heisenberg::MultithreadedRendering;
namespace rc = heisenberg::RenderCommandSystem;

struct CommandBindings {
    hw::Pipeline pipeline;
    hw::DescriptorSet descriptors;
};

struct CommandBuildContext {
    const WorkPartition& partition;
    const mt::RenderSnapshot& snapshot;
    const PreparedLayer& prepared;
    const CommandBindings& bindings;
    rc::CommandBuilder& builder;
    std::stop_token stop;
};

struct LayerWork {
    std::optional<size_t> layer;
    uint32_t cost = 1;
    OperatorDescriptor operation;
    CommandBindings bindings;
    std::function<void(const mt::RenderSnapshot&, PreparedLayer&, std::stop_token)> evaluate;
    // With no recorder, dispatch the resolved compute pipeline directly.
    std::function<void(const CommandBuildContext&)> record;
};

struct WorkItem {
    size_t passIndex;
    uint64_t pass;
    LayerWork work;
    bool workerOnly = false;
};

struct LocalList {
    size_t passIndex;
    rc::CommandList commands;
};

using PartitionResult = std::vector<LocalList>;

} // namespace heisenberg::ParallelRendering
