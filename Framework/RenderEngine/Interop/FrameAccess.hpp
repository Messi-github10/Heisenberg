#pragma once

#include <RenderEngine/RenderedFrame.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>

namespace heisenberg::renderer {
// Native image access for GPU interop, presentation and backend tests.
struct FrameAccess {
    static RenderedFrame create(
        const vulkan::VulkanImageContext&,
        VkExtent2D,
        VkImageUsageFlags,
        effects::GraphImageContract,
        int64_t position,
        AVRational
    );
    static vulkan::VulkanImageRef image(const RenderedFrame&);
    static vulkan::VulkanSyncPoint completionSignal(const RenderedFrame&);
    static vulkan::VulkanImageContext deviceContext(const RenderedFrame&);

    static void publish(RenderedFrame& frame) {
        frame.publish();
    }

    static void complete(RenderedFrame& frame) { frame.complete(); }

    static void release(const RenderedFrame&, vulkan::VulkanSyncPoint);
};
} // namespace heisenberg::renderer
