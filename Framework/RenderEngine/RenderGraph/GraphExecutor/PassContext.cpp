#include "PassContext.hpp"

#include <RenderEngine/RenderGraph/GraphCompiler/GraphCompiler.hpp>

namespace heisenberg::RenderGraph {

hw::BufferRange PassContext::buffer(GraphResourceHandle h, hw::Access state, Range range) const {
    range = range.normalized(resources_.desc(h).length());
    check(h, ResourceType::Buffer, state, range);
    return {std::get<hw::Buffer>(resources_.physical(h)), range.offset, range.count};
}

hw::Texture PassContext::texture(GraphResourceHandle h, hw::Access state, uint32_t mip) const {
    check(h, ResourceType::Image, state, {mip, 1});
    return std::get<hw::Texture>(resources_.physical(h));
}

} // namespace heisenberg::RenderGraph
