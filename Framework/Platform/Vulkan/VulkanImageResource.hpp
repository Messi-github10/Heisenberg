#pragma once

#include "VulkanImage.hpp"
#include <memory>

namespace heisenberg::platform {

class VulkanImageResource {
public:
    explicit VulkanImageResource(const VulkanImageContext& context);
    ~VulkanImageResource();

    VulkanImageResource(const VulkanImageResource&) = delete;
    VulkanImageResource& operator=(const VulkanImageResource&) = delete;

    bool ensure(VkExtent2D extent, VkImageUsageFlags usage,
                const GraphImageContract& contract);
    void reset();
    VulkanImageRef ref(VulkanSyncPoint ready = {}) const;

    VkImageLayout layout() const {
        return layout_;
    }
    void setLayout(VkImageLayout layout) {
        layout_ = layout;
    }

private:


    VulkanImageContext context_;
    VkImage image_             = VK_NULL_HANDLE;
    VkImageView view_          = VK_NULL_HANDLE;
    std::shared_ptr<void> allocation_;
    VkExtent2D extent_         = {};
    VkFormat vkFormat_         = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage_   = 0;
    VkImageLayout layout_      = VK_IMAGE_LAYOUT_UNDEFINED;
    uint64_t generation_       = 0;
    GraphImageContract contract_ = {};
};

} // namespace heisenberg::platform
