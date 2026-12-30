#include <Resources/ResourceBusy.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>

#include "VulkanImageResource.hpp"

#include <Utiles/Logger/Logger.hpp>
#include <volk.h>

#include <limits>

namespace heisenberg::vulkan {

VulkanImageResource::VulkanImageResource(const VulkanImageContext& context) : context_(context) {}

VulkanImageResource::~VulkanImageResource() {
    reset();
}

bool VulkanImageResource::ensure(
    VkExtent2D extent,
    VkImageUsageFlags usage,
    const GraphImageContract& contract
) {
    const VkFormat vkFormat =
        contract.format == effects::ImageType::RGBA16F ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_UNDEFINED;
    if (image_ && extent_.width == extent.width && extent_.height == extent.height && vkFormat_ == vkFormat &&
        usage_ == usage) {
        contract_ = contract;
        return true;
    }

    reset();
    if (!context_.device || extent.width == 0 || extent.height == 0 || vkFormat == VK_FORMAT_UNDEFINED) {
        return false;
    }

    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = vkFormat;
    imageInfo.extent = {extent.width, extent.height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    try {
        auto owner = renderer::VulkanContext::shared();
        if (VkDevice(owner->device()) != context_.device) {
            return false;
        }
        allocation_ = owner->allocator().image(imageInfo, image_, false);
    } catch (const resource::ResourceBusy&) {
        throw;
    } catch (const std::exception& error) {
        LOG_ERROR("Vulkan image allocation failed: {}", error.what());
        return false;
    }

    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = image_;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = vkFormat;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if (vkCreateImageView(context_.device, &viewInfo, nullptr, &view_) != VK_SUCCESS) {
        LOG_ERROR("Vulkan image: vkCreateImageView failed");
        reset();
        return false;
    }

    extent_ = extent;
    vkFormat_ = vkFormat;
    usage_ = usage;
    contract_ = contract;
    layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    ++generation_;
    return true;
}

void VulkanImageResource::reset() {
    if (!context_.device) {
        return;
    }
    if (view_) {
        vkDestroyImageView(context_.device, view_, nullptr);
    }
    allocation_.reset();
    view_ = VK_NULL_HANDLE;
    image_ = VK_NULL_HANDLE;
    extent_ = {};
    vkFormat_ = VK_FORMAT_UNDEFINED;
    usage_ = 0;
    contract_ = {};
    layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
}

VulkanImageRef VulkanImageResource::ref(VulkanSyncPoint ready) const {
    VulkanImageRef result;
    result.image = image_;
    result.view = view_;
    result.vkFormat = vkFormat_;
    result.extent = extent_;
    result.usage = usage_;
    result.layout = layout_;
    result.queueFamilyIndex = context_.queueFamilyIndex;
    result.ready = ready;
    result.generation = generation_;
    result.contract = contract_;
    return result;
}

} // namespace heisenberg::vulkan
