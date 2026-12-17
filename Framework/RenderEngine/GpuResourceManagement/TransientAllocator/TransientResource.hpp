#pragma once
#include "../ResourcePool/TexturePool.hpp"
#include "../ResourcePool/BufferPool.hpp"
#include <variant>
#include <vector>

namespace heisenberg::GpuResourceManagement {

using ResourceSpec = std::variant<hw::BufferDescriptor, hw::TextureDescriptor>;
struct TransientResource {
    uint32_t id;
    ResourceSpec descriptor;
    uint32_t first, last; // Pass identifiers, not execution timestamps.
    uint64_t size, alignment;
    uint32_t memoryTypes;
    bool allowAlias = true;
};
struct PassDependency { uint32_t before, after; };

} // namespace heisenberg::GpuResourceManagement
