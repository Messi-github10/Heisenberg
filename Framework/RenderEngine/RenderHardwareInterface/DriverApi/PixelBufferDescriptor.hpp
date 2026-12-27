#pragma once
#include <ResourceSystem/Interface/DriverTypes.hpp>

namespace heisenberg::RenderHardwareInterface {

struct CopyTexture {
    Texture source, target;
    Region sourceRegion;
    Offset targetOffset{};
    uint32_t targetMip = 0;
};

// Packed color formats use one plane. Zero pitch means tightly packed rows.
struct PixelBufferDescriptor {
    Buffer buffer;
    Texture texture;
    Format format;
    Region region;
    uint64_t offset = 0;
    uint32_t rowBytes = 0, imageRows = 0;
};

} // namespace heisenberg::RenderHardwareInterface
