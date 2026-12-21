#pragma once
#include "VulkanTexture.hpp"
#include "VulkanCommands.hpp"
#include <Platform/Vulkan/VulkanImage.hpp>
#include <RenderEngine/GpuResourceManagement/ResourceLifetime/ExternalImageLease.hpp>
#include <Platform/D3D11/D3D11VulkanInterop.hpp>
extern "C" {
#include <libplacebo/vulkan.h>
}

namespace heisenberg::RenderHardwareInterface {

struct VulkanImageLease final : ImageLease {
    platform::VulkanImageRef image;
    VkImageLayout returnLayout;
    std::function<void(platform::VulkanSyncPoint)> giveBack;
    GpuResourceManagement::ExternalImageLease tracking;
    explicit VulkanImageLease(const platform::VulkanImageRef&);
    ~VulkanImageLease() override;
    void release(platform::VulkanSyncPoint completed = {});
};

// Synchronous callers retain their own images through completion. An omitted
// ready point here means the producer has already finished.
ExternalImage borrowSynchronous(platform::VulkanImageRef, TextureDescriptor, bool destination,
                               std::function<void(platform::VulkanSyncPoint)> completed = {});
// Platform-owned destination, undefined before the first full-image write.
// The owner keeps the allocation alive until the returned completion fires.
ExternalImage borrowDestination(platform::VulkanImageRef, TextureDescriptor);
ExternalImage borrowImage(platform::VulkanImageRef, TextureDescriptor,
                          std::function<void(platform::VulkanSyncPoint)> giveBack);
std::shared_ptr<VulkanTexture> acquireImage(VulkanCommands&, uint32_t family, const ExternalImage&);

inline ExternalImage borrowD3D11(std::shared_ptr<renderer::D3D11VulkanInterop> source,
                                 platform::VulkanImageRef frame) {
    require(source != nullptr, "Missing D3D11 adapter");
    TextureDescriptor desc{{frame.extent.width, frame.extent.height, 1}, Format::RGBA16F,
                           Usage::Sampled | Usage::Storage};
    return borrowImage(frame, desc, [source = std::move(source), frame](auto done) {
        source->releaseFrame(frame,done);
    });
}

// Caller keeps the provider and texture alive until the submitted batch completes.
ExternalImage borrowPlacebo(pl_gpu, pl_tex, Format, Usage, uint64_t generation);

} // namespace heisenberg::RenderHardwareInterface
