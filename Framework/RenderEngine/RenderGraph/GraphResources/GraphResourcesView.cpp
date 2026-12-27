#include "GraphResources.hpp"

namespace heisenberg::RenderGraph {

GraphResources::GraphResources(
    std::shared_ptr<const GraphBuilder> builder,
    GraphPlan plan,
    ExternalBindings inputs
)
    : builder_(std::move(builder)), plan_(std::move(plan)), inputs_(std::move(inputs)) {}

const GraphResourceDesc& GraphResources::desc(GraphResourceHandle h) const {
    const auto& graph = builder_->graph();
    return graph.desc(graph.index(h));
}

hw::View GraphResources::view(NodeId node, Range range) const {
    auto it = views_.find({node, range});
    if (it == views_.end()) {
        throw std::invalid_argument("Expected a declared compute view range");
    }
    return it->second;
}

} // namespace heisenberg::RenderGraph
