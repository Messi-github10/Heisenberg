#include "PassContext.hpp"
#include "../GraphCompiler/GraphCompiler.hpp"

namespace heisenberg::RenderGraph {

NodeId PassContext::check(GraphResourceHandle h, ResourceType type, hw::Access state, Range range) const {
    const auto& graph = resources_.builder().graph();
    auto node = graph.index(h);
    if (h.type == type)
        for (const auto& a : pass_.accesses)
            if (a.node == node && a.state == state && a.range.contains(range)) return node;
    throw GraphError(pass_.id,node,pass_.descriptor.name + ": undeclared resource, usage or range");
}

hw::BufferRange PassContext::buffer(GraphResourceHandle h, hw::Access state, Range range) const {
    range = range.normalized(resources_.desc(h).length());
    check(h,ResourceType::Buffer,state,range);
    return {std::get<hw::Buffer>(resources_.physical(h)),range.offset,range.count};
}

hw::Texture PassContext::texture(GraphResourceHandle h, hw::Access state, uint32_t mip) const {
    check(h,ResourceType::Image,state,{mip,1});
    return std::get<hw::Texture>(resources_.physical(h));
}

hw::View PassContext::view(GraphResourceHandle h, hw::Access state, Range range) const {
    range = range.normalized(resources_.desc(h).length());
    auto node = check(h,ResourceType::Image,state,range);
    return resources_.view(node,range);
}

} // namespace heisenberg::RenderGraph
