#pragma once
#include <ResourceSystem/Interface/BufferDescriptor.hpp>
#include <ResourceSystem/Interface/TextureDescriptor.hpp>
#include "SamplerDescriptor.hpp"
#include "Program.hpp"
#include <variant>

namespace heisenberg::RenderHardwareInterface {

struct ComputeLayout {
    std::vector<Binding> bindings;
    Groups localSize;
    uint32_t pushConstantBytes;
};

struct ViewInfo {
    Texture parent;
    TextureDescriptor texture;
    uint32_t baseMip, levels;
};

// Immutable CPU metadata. A strong reference prevents closing this handle
// while a worker builds a list or the render thread prepares replay.
struct ResourceInfo {
    ResourceId id;
    std::variant<BufferDescriptor, TextureDescriptor, ViewInfo, SamplerDescriptor, ComputeLayout> description;
};

} // namespace heisenberg::RenderHardwareInterface
