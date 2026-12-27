#pragma once

#include "VulkanBuffer.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/ExternalImage.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/PixelBufferDescriptor.hpp>

namespace heisenberg::RenderHardwareInterface {

VkFormat nativeFormat(Format);
VkImageUsageFlags imageUsage(Usage);

struct VulkanTexture {
    TextureDescriptor desc;
    VkImage image{};
    MemoryAllocator::Block memory;
    std::shared_ptr<ImageLease> lease;
    void allocate(MemoryAllocator&, VkPhysicalDevice, TextureDescriptor);
    VkBufferImageCopy region(const PixelBufferDescriptor&, const VulkanBuffer&, bool upload) const;
};

struct VulkanView {
    VulkanView(VkDevice, std::shared_ptr<VulkanTexture>, ViewDescriptor);
    ~VulkanView();
    VkDevice device;
    VkImageView view{};
    std::shared_ptr<VulkanTexture> texture;
    uint32_t levels;
};

} // namespace heisenberg::RenderHardwareInterface
