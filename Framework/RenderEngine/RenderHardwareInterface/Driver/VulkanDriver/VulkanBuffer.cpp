#include "VulkanBuffer.hpp"
#include "VulkanSync.hpp"

namespace heisenberg::RenderHardwareInterface {

VulkanBuffer::VulkanBuffer(MemoryAllocator& allocator, BufferDescriptor d, bool staging) : desc(d) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = d.size;
    if (has(d.usage, Usage::Storage)) info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (has(d.usage, Usage::Uniform)) info.usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (has(d.usage, Usage::CopySrc)) info.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (has(d.usage, Usage::CopyDst)) info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    require(d.size && info.usage && !has(d.usage, Usage::Sampled), "Invalid buffer descriptor");
    memory = allocator.buffer(info, buffer, staging, has(d.usage, Usage::CopyDst));
}

void VulkanBuffer::check(Usage usage, uint64_t offset, uint64_t size) const {
    require(has(desc.usage, usage) && size && offset <= desc.size && size <= desc.size - offset,
            "Invalid buffer usage or range");
}

} // namespace heisenberg::RenderHardwareInterface
