#include "TexturePool.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace heisenberg::resource::gpu {

uint64_t TexturePool::bytes(const Descriptor& d) {
    auto [w, h, z] = d.size;
    if (!w || !h || !z || !d.levels || d.levels > std::bit_width(std::max({w, h, z})) || !uint32_t(d.usage) ||
        hw::has(d.usage, hw::Usage::Uniform)) {
        throw std::invalid_argument("Invalid pooled texture");
    }
    uint64_t stride;
    switch (d.format) {
    case hw::Format::R8:
        stride = 1;
        break;
    case hw::Format::RGBA8:
    case hw::Format::BGRA8:
    case hw::Format::R32F:
        stride = 4;
        break;
    case hw::Format::RGBA16F:
        stride = 8;
        break;
    case hw::Format::RGBA32F:
        stride = 16;
        break;
    default:
        throw std::invalid_argument("Unknown texture format");
    }
    uint64_t total = 0;
    for (uint32_t i = 0; i < d.levels; ++i) {
        if (uint64_t(w) * h > (UINT64_MAX - total) / stride / z) {
            throw std::overflow_error("Texture byte count");
        }
        total += stride * w * h * z;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
        z = std::max(1u, z / 2);
    }
    return total;
}

// The current driver exposes only single-sample 2D images and 3D LUTs.
bool TexturePool::compatible(const Descriptor& a, const Descriptor& b) {
    return a.size.width == b.size.width && a.size.height == b.size.height && a.size.depth == b.size.depth &&
           a.format == b.format && a.levels == b.levels && a.dedicated == b.dedicated &&
           hw::has(a.usage, b.usage);
}

} // namespace heisenberg::resource::gpu
