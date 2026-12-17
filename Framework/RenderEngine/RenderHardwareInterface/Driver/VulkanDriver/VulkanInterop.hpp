#pragma once
#include "VulkanTexture.hpp"
#include "VulkanCommands.hpp"
#include <RenderEngine/FilterGraph/Common/FilterCommon.hpp>
#include <RenderEngine/GpuResourceManagement/ResourceLifetime/ExternalImageLease.hpp>
#include <Platform/D3D11/D3D11VulkanInterop.hpp>
extern "C" {
#include <libplacebo/vulkan.h>
}

namespace heisenberg::RenderHardwareInterface {

struct VulkanImageLease final : ImageLease {
    filtergraph::VulkanImageRef image;
    std::function<void(filtergraph::VulkanSyncPoint)> giveBack;
    GpuResourceManagement::ExternalImageLease tracking;
    explicit VulkanImageLease(const filtergraph::VulkanImageRef&);
    ~VulkanImageLease() override;
    void release(filtergraph::VulkanSyncPoint completed = {});
};

// The adapter owns the slot exclusively until return. It may enqueue a wait on
// the completion point on the shared graphics queue during the return call.
ExternalImage borrowImage(filtergraph::VulkanImageRef, TextureDescriptor,
                          std::function<void(filtergraph::VulkanSyncPoint)> giveBack);
std::shared_ptr<VulkanTexture> acquireImage(VulkanCommands&, uint32_t family, const ExternalImage&);

inline ExternalImage borrowD3D11(std::shared_ptr<renderer::D3D11VulkanInterop> source,
                                 filtergraph::VulkanImageRef frame) {
    require(source != nullptr, "Missing D3D11 adapter");
    TextureDescriptor desc{{frame.extent.width, frame.extent.height, 1}, Format::RGBA16F,
                           Usage::Sampled | Usage::Storage};
    return borrowImage(frame, desc, [source = std::move(source)](auto done) {
        source->releaseFrame(done);
    });
}

// Caller keeps the provider and texture alive until the submitted batch completes.
ExternalImage borrowPlacebo(pl_gpu, pl_tex, Format, Usage, uint64_t generation);

} // namespace heisenberg::RenderHardwareInterface
