#pragma once
#include <ResourceSystem/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>
#include <ResourceSystem/Interface/BufferDescriptor.hpp>

namespace heisenberg::RenderHardwareInterface {

struct VulkanBuffer {
    VulkanBuffer(MemoryAllocator&, BufferDescriptor, bool staging = false);
    void check(Usage required, uint64_t offset, uint64_t size) const;
    BufferDescriptor desc;
    VkBuffer buffer{};
    MemoryAllocator::Block memory;
};

} // namespace heisenberg::RenderHardwareInterface
