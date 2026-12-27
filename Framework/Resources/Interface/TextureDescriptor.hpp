#pragma once

#include "DriverTypes.hpp"

namespace heisenberg::RenderHardwareInterface {

struct TextureDescriptor {
    Extent size;
    Format format = Format::RGBA8;
    Usage usage = Usage::Storage | Usage::Sampled;
    uint32_t levels = 1;
    bool dedicated = false;
};

struct ViewDescriptor {
    Texture texture;
    uint32_t baseMip = 0, levels = 1;
};

} // namespace heisenberg::RenderHardwareInterface
