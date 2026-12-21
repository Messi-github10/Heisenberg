#pragma once
#include <Common/ImageContract.hpp>
#include <vulkan/vulkan.h>

namespace heisenberg::platform {
using effects::GraphImageContract;
using effects::kWorkingImageContract;

struct VulkanSyncPoint {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t    value     = 0;

    bool valid() const {
        return semaphore != VK_NULL_HANDLE;
    }
};

struct VulkanImageRef {
    VkImage           image            = VK_NULL_HANDLE;
    VkImageView       view             = VK_NULL_HANDLE;
    VkFormat          vkFormat         = VK_FORMAT_UNDEFINED;
    VkExtent2D        extent           = {};
    VkImageUsageFlags usage            = 0;
    VkImageLayout     layout           = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t          queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VulkanSyncPoint   ready            = {};
    uint64_t          generation       = 0;
    GraphImageContract contract         = {};

    bool valid() const {
        return image != VK_NULL_HANDLE
            && vkFormat != VK_FORMAT_UNDEFINED
            && extent.width > 0
            && extent.height > 0;
    }
};

struct VulkanImageContext {
    VkInstance       instance          = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice    = VK_NULL_HANDLE;
    VkDevice         device            = VK_NULL_HANDLE;
    VkQueue          queue             = VK_NULL_HANDLE;
    uint32_t         queueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
    // Execution semantics supplied by the caller, not a color transform policy.
    GraphImageContract imageContract = kWorkingImageContract;
};

} // namespace heisenberg::platform
