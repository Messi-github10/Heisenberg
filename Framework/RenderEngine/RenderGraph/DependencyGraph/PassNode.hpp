#pragma once

#include <RenderEngine/RenderGraph/GraphBuilder/PassDescriptor.hpp>

#include <set>

namespace heisenberg::RenderGraph {

struct PassNode {
    PassId id;
    PassDescriptor descriptor;
    std::vector<ResourceAccess> accesses;
    std::set<PassId> predecessors, successors;
};

} // namespace heisenberg::RenderGraph
