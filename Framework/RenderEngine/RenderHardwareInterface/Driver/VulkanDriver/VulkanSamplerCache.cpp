#include "VulkanSamplerCache.hpp"

namespace heisenberg::RenderHardwareInterface {

VulkanSampler::~VulkanSampler() {
    vkDestroySampler(device, sampler, nullptr);
}

std::shared_ptr<VulkanSampler> VulkanSamplerCache::get(VkDevice device, SamplerDescriptor d) {
    auto& cached = entries_[d];
    if (auto existing = cached.lock()) {
        return existing;
    }
    auto result = std::make_shared<VulkanSampler>();
    result->device = device;
    result->desc = d;
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = d.magnification == Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = d.minification == Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode =
        d.mip == Filter::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW =
        d.address == Address::Clamp    ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
        : d.address == Address::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT
                                       : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    info.maxLod = VK_LOD_CLAMP_NONE;
    checkVk(vkCreateSampler(device, &info, nullptr, &result->sampler), "sampler");
    cached = result;
    return result;
}

} // namespace heisenberg::RenderHardwareInterface
