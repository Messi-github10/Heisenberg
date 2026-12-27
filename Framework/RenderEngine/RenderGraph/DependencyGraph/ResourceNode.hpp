#pragma once

#include <RenderEngine/RenderGraph/GraphResources/GraphResourceHandle.hpp>

#include <vector>

namespace heisenberg::RenderGraph {

struct ResourceNode {
    GraphResourceHandle handle;
    NodeId previous = invalid;
    PassId producer = invalid;
    std::vector<PassId> consumers;
    bool inPlace = false;
};

} // namespace heisenberg::RenderGraph
