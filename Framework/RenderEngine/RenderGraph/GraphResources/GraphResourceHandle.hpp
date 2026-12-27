#pragma once

#include <compare>
#include <cstdint>

namespace heisenberg::RenderGraph {

using PassId = uint32_t;
using NodeId = uint32_t;
inline constexpr uint32_t invalid = UINT32_MAX;

enum class ResourceType { Buffer, Image };

struct GraphResourceHandle {
    uint64_t graph = 0;
    ResourceType type{};
    uint32_t id = invalid;
    uint32_t version = 0;
    auto operator<=>(const GraphResourceHandle&) const = default;
};

} // namespace heisenberg::RenderGraph
