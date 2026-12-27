#pragma once
#include "VulkanTexture.hpp"
#include "VulkanCommands.hpp"
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>
#include <ResourceSystem/Lifetime/ExternalImageLease.hpp>

namespace heisenberg::RenderHardwareInterface {

struct VulkanImageLease final : ImageLease {
    vulkan::VulkanImageRef image;
    VkImageLayout returnLayout;
    std::function<void(vulkan::VulkanSyncPoint)> giveBack;
    resource::gpu::ExternalImageLease tracking;
    explicit VulkanImageLease(const vulkan::VulkanImageRef&);
    ~VulkanImageLease() override;
    void release(vulkan::VulkanSyncPoint completed = {});
};

// Synchronous callers retain their own images through completion. An omitted
// ready point here means the producer has already finished.
ExternalImage borrowSynchronous(vulkan::VulkanImageRef, TextureDescriptor, bool destination,
                               std::function<void(vulkan::VulkanSyncPoint)> completed = {});
// Caller-owned destination, undefined before the first full-image write.
// The owner keeps the allocation alive until the returned completion fires.
ExternalImage borrowDestination(vulkan::VulkanImageRef, TextureDescriptor);
ExternalImage borrowImage(vulkan::VulkanImageRef, TextureDescriptor,
                          std::function<void(vulkan::VulkanSyncPoint)> giveBack);
std::shared_ptr<VulkanTexture> acquireImage(VulkanCommands&, uint32_t family, const ExternalImage&);

} // namespace heisenberg::RenderHardwareInterface
