#pragma once

#include "PixelBufferDescriptor.hpp"

#include <Resources/Interface/TextureDescriptor.hpp>

#include <algorithm>
#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {

inline void validateRegion(const TextureDescriptor& d, const Region& region) {
    auto [extent, offset, mip] = region;
    if (mip >= d.levels || mip >= 32) {
        throw std::invalid_argument("Invalid mip level");
    }
    auto fits = [mip](uint32_t n, uint32_t start, uint32_t size) {
        return n && uint64_t(start) + n <= std::max(1u, size >> mip);
    };
    if (!fits(extent.width, offset.x, d.size.width) || !fits(extent.height, offset.y, d.size.height) ||
        !fits(extent.depth, offset.z, d.size.depth)) {
        throw std::invalid_argument("Copy outside texture mip");
    }
}

inline void
validateTextureCopy(const CopyTexture& c, const TextureDescriptor& src, const TextureDescriptor& dst) {
    if (c.source == c.target || src.format != dst.format || (src.size.depth > 1) != (dst.size.depth > 1) ||
        !has(src.usage, Usage::CopySrc) || !has(dst.usage, Usage::CopyDst)) {
        throw std::invalid_argument("Incompatible texture copy");
    }
    validateRegion(src, c.sourceRegion);
    validateRegion(dst, {c.sourceRegion.extent, c.targetOffset, c.targetMip});
}

struct PixelLayout {
    uint32_t rowPixels;
    uint64_t bytes;
};

inline PixelLayout pixelLayout(const PixelBufferDescriptor& p, const TextureDescriptor& d, bool upload) {
    if (p.format != d.format || !has(d.usage, upload ? Usage::CopyDst : Usage::CopySrc)) {
        throw std::invalid_argument("Invalid pixel copy format or usage");
    }
    validateRegion(d, p.region);
    auto [w, h, z] = p.region.extent;
    uint32_t bytes = p.format == Format::R8        ? 1
                     : p.format == Format::RGBA16F ? 8
                     : p.format == Format::RGBA32F ? 16
                                                   : 4;
    uint64_t pitch = p.rowBytes ? p.rowBytes : uint64_t(w) * bytes;
    uint64_t rows = p.imageRows ? p.imageRows : h;
    if (pitch < uint64_t(w) * bytes || pitch > INT32_MAX || rows < h || pitch % bytes || p.offset % bytes) {
        throw std::invalid_argument("Invalid pixel pitch or offset");
    }
    uint64_t lastRow = (z - 1) * rows + h - 1;
    if (lastRow > (UINT64_MAX - uint64_t(w) * bytes) / pitch) {
        throw std::invalid_argument("Pixel range overflow");
    }
    return {p.rowBytes / bytes, lastRow * pitch + uint64_t(w) * bytes};
}

} // namespace heisenberg::RenderHardwareInterface
