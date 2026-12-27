#pragma once

#include <volk.h>

#include <cstdint>

namespace heisenberg::renderer {
// Coherent memory alone may be write-combined. Favor cached CPU reads for
// download and pixel conversion, retaining the first compatible fallback.
inline uint32_t readbackMemoryType(const VkPhysicalDeviceMemoryProperties& properties, uint32_t mask) {
    constexpr VkMemoryPropertyFlags required =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t fallback = UINT32_MAX;
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        const auto flags = properties.memoryTypes[i].propertyFlags;
        if (!(mask & (1u << i)) || (flags & required) != required) {
            continue;
        }
        if (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) {
            return i;
        }
        if (fallback == UINT32_MAX) {
            fallback = i;
        }
    }
    return fallback;
}
} // namespace heisenberg::renderer
