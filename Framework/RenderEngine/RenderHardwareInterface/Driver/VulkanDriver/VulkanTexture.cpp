#include "VulkanTexture.hpp"
#include "VulkanSync.hpp"
#include <bit>
#include <algorithm>

namespace heisenberg::RenderHardwareInterface {

VkFormat nativeFormat(Format format) {
    switch (format) {
    case Format::R8: return VK_FORMAT_R8_UNORM;
    case Format::RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::BGRA8: return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::RGBA16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::RGBA32F: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::R32F: return VK_FORMAT_R32_SFLOAT;
    }
    throw std::invalid_argument("Unsupported texture format");
}

VkImageUsageFlags imageUsage(Usage usage) {
    VkImageUsageFlags flags = 0;
    if (has(usage, Usage::Storage)) flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (has(usage, Usage::Sampled)) flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (has(usage, Usage::CopySrc)) flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (has(usage, Usage::CopyDst)) flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    require(flags && !has(usage, Usage::Uniform), "Invalid texture usage");
    return flags;
}

void VulkanTexture::allocate(MemoryAllocator& allocator, VkPhysicalDevice gpu, TextureDescriptor d) {
    desc = d;
    auto [w,h,z] = d.size;
    require(w && h && z && d.levels && d.levels <= std::bit_width(std::max({w,h,z})), "Invalid extent/mips");
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = z > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = nativeFormat(d.format);
    info.extent = {w,h,z};
    info.mipLevels = d.levels;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.usage = imageUsage(d.usage);
    VkImageFormatProperties props{};
    checkVk(vkGetPhysicalDeviceImageFormatProperties(gpu, info.format, info.imageType, info.tiling,
                                                    info.usage, 0, &props), "image format");
    require(w <= props.maxExtent.width && h <= props.maxExtent.height &&
            z <= props.maxExtent.depth && d.levels <= props.maxMipLevels, "Image exceeds device limits");
    memory = allocator.image(info, image, d.dedicated);
}

VulkanView::VulkanView(VkDevice d, std::shared_ptr<VulkanTexture> t, ViewDescriptor v)
    : device(d), texture(std::move(t)), levels(v.levels) {
    auto& desc = texture->desc;
    require(levels && v.baseMip < desc.levels && levels <= desc.levels - v.baseMip &&
            (has(desc.usage, Usage::Storage) || has(desc.usage, Usage::Sampled)), "Invalid texture view");
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = texture->image;
    info.viewType = desc.size.depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    info.format = nativeFormat(desc.format);
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, v.baseMip, levels, 0, 1};
    checkVk(vkCreateImageView(device, &info, nullptr, &view), "image view");
}
VulkanView::~VulkanView() { vkDestroyImageView(device, view, nullptr); }

VkBufferImageCopy VulkanTexture::region(const PixelBufferDescriptor& p, const VulkanBuffer& b, bool upload) const {
    auto [extent, offset, mip] = p.region;
    auto [w,h,z] = extent;
    auto [x,y,slice] = offset;
    require(mip < desc.levels && p.format == desc.format &&
            has(desc.usage, upload ? Usage::CopyDst : Usage::CopySrc), "Invalid pixel copy");
    auto fits = [mip](uint32_t n, uint32_t start, uint32_t size) {
        return n && uint64_t(start) + n <= std::max(1u, size >> mip);
    };
    require(fits(w,x,desc.size.width) && fits(h,y,desc.size.height) && fits(z,slice,desc.size.depth),
            "Pixel copy outside mip");
    uint32_t bytes = p.format == Format::R8 ? 1 : p.format == Format::RGBA16F ? 8 :
                     p.format == Format::RGBA32F ? 16 : 4;
    uint64_t pitch = p.rowBytes ? p.rowBytes : uint64_t(w)*bytes;
    uint64_t rows = p.imageRows ? p.imageRows : h;
    require(pitch >= uint64_t(w)*bytes && pitch <= INT32_MAX && rows >= h &&
            pitch % bytes == 0 && p.offset % bytes == 0, "Invalid pixel pitch");
    uint64_t lastRow = (z-1)*rows + h-1;
    require(lastRow < UINT64_MAX / pitch, "Pixel offset overflow");
    b.check(upload ? Usage::CopySrc : Usage::CopyDst, p.offset, lastRow*pitch + uint64_t(w)*bytes);
    return {p.offset, p.rowBytes / bytes, p.imageRows, {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1},
            {int32_t(x),int32_t(y),int32_t(slice)}, {w,h,z}};
}

} // namespace heisenberg::RenderHardwareInterface
