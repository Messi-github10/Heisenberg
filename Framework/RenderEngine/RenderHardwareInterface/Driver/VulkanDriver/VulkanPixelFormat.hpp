#pragma once

#include <Common/ImageFormat.hpp>

#include <vulkan/vulkan.h>

namespace heisenberg::vulkan {
inline VkFormat toVulkanFormat(media::FormatId id) {
    switch (media::imageFormatToPixelLayout(id)) {
    case media::PixelLayout::B8G8R8A8_UNORM:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case media::PixelLayout::R16G16B16A16_SFLOAT:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case media::PixelLayout::R16_UNORM:
        return VK_FORMAT_R16_UNORM;
    case media::PixelLayout::R32G32B32A32_SFLOAT:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case media::PixelLayout::R32_SFLOAT:
        return VK_FORMAT_R32_SFLOAT;
    case media::PixelLayout::R32_UINT:
        return VK_FORMAT_R32_UINT;
    case media::PixelLayout::R8G8B8A8_UNORM:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case media::PixelLayout::R8_UNORM:
        return VK_FORMAT_R8_UNORM;
    case media::PixelLayout::UNDEFINED:
        return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

inline media::FormatId fromVulkanFormat(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM:
        return media::imageFormatFromPixelLayout(media::PixelLayout::B8G8R8A8_UNORM);
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R16G16B16A16_SFLOAT);
    case VK_FORMAT_R16_UNORM:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R16_UNORM);
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R32G32B32A32_SFLOAT);
    case VK_FORMAT_R32_SFLOAT:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R32_SFLOAT);
    case VK_FORMAT_R32_UINT:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R32_UINT);
    case VK_FORMAT_R8G8B8A8_UNORM:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R8G8B8A8_UNORM);
    case VK_FORMAT_R8_UNORM:
        return media::imageFormatFromPixelLayout(media::PixelLayout::R8_UNORM);
    case VK_FORMAT_UNDEFINED:
        return media::imageFormatFromPixelLayout(media::PixelLayout::UNDEFINED);
    default:
        return media::toFormatId(media::ImageType::none);
    }
}
} // namespace heisenberg::vulkan
