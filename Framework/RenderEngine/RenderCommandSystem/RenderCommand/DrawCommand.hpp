#pragma once

#include "ResourceBindings.hpp"

#include <optional>

namespace heisenberg::RenderCommandSystem {

enum class IndexType { UInt16, UInt32 };

// Reserved for the graphics pipeline. Count and first refer to indices if indexed.
struct DrawCommand {
    hw::Pipeline pipeline;
    ResourceBindings bindings;
    ParameterRange constants;
    hw::BufferRange vertices;
    uint32_t stride;
    std::optional<hw::BufferRange> indices;
    IndexType indexType = IndexType::UInt32;
    uint32_t first = 0, count = 0;
    int32_t baseVertex = 0;
    uint32_t firstInstance = 0, instances = 1;
};

} // namespace heisenberg::RenderCommandSystem
