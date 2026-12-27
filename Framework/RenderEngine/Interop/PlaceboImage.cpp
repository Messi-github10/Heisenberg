#include "PlaceboImage.hpp"

#include <Resources/Runtime/Vulkan/VulkanContext.hpp>

namespace heisenberg::RenderHardwareInterface {
ExternalImage borrowPlacebo(pl_gpu gpu, pl_tex tex, Format format, Usage usage, uint64_t generation) {
    auto vk = pl_vulkan_get(gpu);
    auto nativeContext = renderer::VulkanContext::shared();
    auto& context = *nativeContext;
    require(
        vk && vk->device == VkDevice(context.device()) && tex && tex->params.h > 0 && !tex->params.d,
        "Expected shared-device libplacebo 2D texture"
    );
    vulkan::VulkanImageRef ref;
    ref.image = pl_vulkan_unwrap(gpu, tex, &ref.vkFormat, &ref.usage);
    ref.extent = {uint32_t(tex->params.w), uint32_t(tex->params.h)};
    ref.layout = VK_IMAGE_LAYOUT_GENERAL;
    ref.queueFamilyIndex = context.graphicsQueueFamily();
    ref.generation = generation;
    auto signal = std::make_shared<VulkanSync>(vk->device);
    ref.ready = {signal->timeline, 1};
    auto held = std::make_shared<bool>(false);
    auto external = borrowImage(
        ref, {{ref.extent.width, ref.extent.height, 1}, format, usage},
        [gpu, tex, signal, held, family = ref.queueFamilyIndex](auto) {
            if (!*held) {
                return;
            }
            // Cancellation can precede queue submission. Wait for the hold even
            // on this path before returning the image without a pending wait.
            signal->wait(1);
            pl_vulkan_release_params release{};
            release.tex = tex;
            release.layout = VK_IMAGE_LAYOUT_GENERAL;
            release.qf = family;
            pl_vulkan_release_ex(gpu, &release);
        }
    );
    pl_vulkan_hold_params hold{};
    hold.tex = tex;
    hold.layout = ref.layout;
    hold.qf = ref.queueFamilyIndex;
    hold.semaphore = {signal->timeline, 1};
    *held = pl_vulkan_hold_ex(gpu, &hold);
    require(*held, "libplacebo image hold failed");
    pl_gpu_flush(gpu);
    return external;
}

} // namespace heisenberg::RenderHardwareInterface
