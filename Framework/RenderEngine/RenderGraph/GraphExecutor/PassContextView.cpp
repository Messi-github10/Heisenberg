#include "PassContext.hpp"

#include <RenderEngine/RenderGraph/GraphCompiler/GraphCompiler.hpp>

namespace heisenberg::RenderGraph {

NodeId PassContext::check(GraphResourceHandle h, ResourceType type, hw::Access state, Range range) const {
    const auto& graph = resources_.builder().graph();
    auto node = graph.index(h);
    if (h.type == type) {
        for (const auto& a : pass_.accesses) {
            if (a.node == node && a.state == state && a.range.contains(range)) {
                return node;
            }
        }
    }
    throw GraphError(pass_.id, node, pass_.descriptor.name + ": undeclared resource, usage or range");
}

hw::View PassContext::view(GraphResourceHandle h, hw::Access state, Range range) const {
    range = range.normalized(resources_.desc(h).length());
    auto node = check(h, ResourceType::Image, state, range);
    return resources_.view(node, range);
}

} // namespace heisenberg::RenderGraph
