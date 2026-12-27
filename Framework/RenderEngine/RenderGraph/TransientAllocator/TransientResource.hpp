#pragma once
#include <ResourceSystem/Pool/TexturePool.hpp>
#include <ResourceSystem/Pool/BufferPool.hpp>
#include <variant>
#include <vector>

namespace heisenberg::RenderGraph {

namespace hw = heisenberg::RenderHardwareInterface;
using ResourceSpec = std::variant<hw::BufferDescriptor, hw::TextureDescriptor>;
struct TransientResource {
    uint32_t id;
    ResourceSpec descriptor;
    uint32_t first, last; // Pass identifiers, not execution timestamps.
    uint64_t size, alignment;
    uint32_t memoryTypes;
    bool allowAlias = true;
    // Equal classes can reuse the same physical object, not just its backing memory.
    uint32_t reuseClass = 0;
};
struct PassDependency { uint32_t before, after; };

} // namespace heisenberg::RenderGraph
