#pragma once
#include "BarrierPlan.hpp"
#include "../GraphCompiler/ResourceLifetimeAnalysis.hpp"

namespace heisenberg::RenderGraph {

struct BarrierPlanner {
    static BarrierPlan plan(std::span<const PassNode>, const AllocationPlan&);
    static std::vector<BarrierStep> resolve(const BarrierPlan&, std::span<const BoundaryState>);
};

} // namespace heisenberg::RenderGraph
