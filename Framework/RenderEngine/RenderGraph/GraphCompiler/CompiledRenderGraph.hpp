#pragma once

#include <RenderEngine/RenderGraph/BarrierPlanner/BarrierPlan.hpp>

#include "ResourceLifetimeAnalysis.hpp"

#include <memory>

namespace heisenberg::RenderGraph {

struct CompiledRenderGraph {
    std::string key;
    std::vector<PassNode> order;
    std::vector<GraphResourceDesc> resources;
    std::vector<NodeId> outputs;
    AllocationPlan allocation;
    BarrierPlan barriers;
};

using GraphPlan = std::shared_ptr<const CompiledRenderGraph>;

} // namespace heisenberg::RenderGraph
