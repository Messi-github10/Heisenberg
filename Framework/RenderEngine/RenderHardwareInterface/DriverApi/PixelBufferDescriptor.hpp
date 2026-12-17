#pragma once
#include "DriverTypes.hpp"

namespace heisenberg::RenderHardwareInterface {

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
