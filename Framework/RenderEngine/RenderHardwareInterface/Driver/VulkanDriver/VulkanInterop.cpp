#include "VulkanInterop.hpp"
#include <utility>
#include <Platform/Vulkan/VulkanContext.hpp>

namespace heisenberg::RenderHardwareInterface {

VulkanImageLease::VulkanImageLease(const platform::VulkanImageRef& ref)
    : image(ref), returnLayout(ref.layout), tracking({std::hash<VkSemaphore>{}(ref.ready.semaphore),
                            std::hash<VkImage>{}(ref.image), ref.generation}, ref.ready.value) {}

VulkanImageLease::~VulkanImageLease() {
    try { release(); } catch (...) {}
}

void VulkanImageLease::release(platform::VulkanSyncPoint completed) {
    if (!tracking.release(tracking.id(), completed.value)) return;
    // Cancellation before submission returns the provider's original ready point.
    if (auto callback = std::exchange(giveBack, {}))
        callback(completed.valid() ? completed : image.ready);
}

ExternalImage borrowPlacebo(pl_gpu gpu, pl_tex tex, Format format, Usage usage, uint64_t generation) {
    auto vk = pl_vulkan_get(gpu);
    auto nativeContext = renderer::VulkanContext::shared();
    auto& context = *nativeContext;
    require(vk && vk->device == VkDevice(context.device()) && tex &&
            tex->params.h > 0 && !tex->params.d, "Expected shared-device libplacebo 2D texture");
    platform::VulkanImageRef ref;
    ref.image = pl_vulkan_unwrap(gpu, tex, &ref.vkFormat, &ref.usage);
    ref.extent = {uint32_t(tex->params.w), uint32_t(tex->params.h)};
    ref.layout = VK_IMAGE_LAYOUT_GENERAL;
    ref.queueFamilyIndex = context.graphicsQueueFamily();
    ref.generation = generation;
    auto signal = std::make_shared<VulkanSync>(vk->device);
    ref.ready = {signal->timeline, 1};
    auto held = std::make_shared<bool>(false);
    auto external = borrowImage(ref, {{ref.extent.width, ref.extent.height, 1}, format, usage},
        [gpu, tex, signal, held, family = ref.queueFamilyIndex](auto) {
            if (!*held) return;
            // Cancellation can precede queue submission. Wait for the hold even
            // on this path before returning the image without a pending wait.
            signal->wait(1);
            pl_vulkan_release_params release{};
            release.tex = tex;
            release.layout = VK_IMAGE_LAYOUT_GENERAL;
            release.qf = family;
            pl_vulkan_release_ex(gpu, &release);
        });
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

ExternalImage borrowSynchronous(platform::VulkanImageRef ref, TextureDescriptor desc, bool destination,
                               std::function<void(platform::VulkanSyncPoint)> completed) {
    require(ref.valid() && (destination ? has(desc.usage, Usage::Storage)
                                       : ref.layout != VK_IMAGE_LAYOUT_UNDEFINED),
            "Invalid synchronous external image");
    auto lease = std::make_shared<VulkanImageLease>(ref);
    if (destination) lease->returnLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    lease->giveBack = std::move(completed);
    return {desc, std::move(lease), ref.generation};
}

ExternalImage borrowDestination(platform::VulkanImageRef ref, TextureDescriptor desc) {
    require(ref.valid() && ref.layout == VK_IMAGE_LAYOUT_UNDEFINED &&
            has(desc.usage, Usage::Storage), "Expected fresh external output");
    auto lease = std::make_shared<VulkanImageLease>(ref);
    lease->returnLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return {desc, std::move(lease), ref.generation};
}

ExternalImage borrowImage(platform::VulkanImageRef ref, TextureDescriptor desc,
                          std::function<void(platform::VulkanSyncPoint)> giveBack) {
    require(ref.valid() && ref.ready.valid() && ref.layout != VK_IMAGE_LAYOUT_UNDEFINED && giveBack,
            "Invalid external image handoff");
    auto lease = std::make_shared<VulkanImageLease>(ref);
    lease->giveBack = std::move(giveBack);
    return {desc, std::move(lease), ref.generation};
}

std::shared_ptr<VulkanTexture> acquireImage(VulkanCommands& commands, uint32_t family,
                                            const ExternalImage& external) {
    auto lease = std::dynamic_pointer_cast<VulkanImageLease>(external.lease);
    require(bool(lease), "Incompatible external image lease");
    auto identity = lease->tracking.id();
    identity.generation = external.generation;
    require(lease->tracking.claim(identity), "Stale or already consumed external image lease");
    const auto& ref = lease->image;
    const auto& desc = external.descriptor;
    auto usage = imageUsage(desc.usage);
    require(ref.generation == external.generation && ref.vkFormat == nativeFormat(desc.format) &&
            desc.size.depth == 1 && desc.levels == 1 && desc.size.width == ref.extent.width &&
            desc.size.height == ref.extent.height && (ref.usage & usage) == usage &&
            (ref.queueFamilyIndex == family || ref.queueFamilyIndex == VK_QUEUE_FAMILY_IGNORED),
            "External image contract mismatch");
    if (ref.ready.valid()) {
        auto& value = commands.waits[ref.ready.semaphore];
        value = std::max(value, ref.ready.value);
    }
    auto texture = std::make_shared<VulkanTexture>();
    texture->desc = desc;
    texture->image = ref.image;
    texture->lease = lease;
    VulkanSync::transition(commands.cmd, ref.image, 1, ref.layout, VK_IMAGE_LAYOUT_GENERAL);
    return texture;
}

} // namespace heisenberg::RenderHardwareInterface
