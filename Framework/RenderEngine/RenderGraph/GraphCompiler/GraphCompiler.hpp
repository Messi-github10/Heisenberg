#pragma once

#include "CompiledRenderGraph.hpp"

namespace heisenberg::RenderGraph {

struct GraphError : std::invalid_argument {
    GraphError(PassId, NodeId, std::string message);
    PassId pass;
    NodeId resource;
};

struct GraphCompiler {
    static GraphPlan compile(const DependencyGraph&);
};

} // namespace heisenberg::RenderGraph
