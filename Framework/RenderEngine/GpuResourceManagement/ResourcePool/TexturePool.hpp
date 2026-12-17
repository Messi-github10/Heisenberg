#pragma once
#include "../ResourceLifetime/ResourcePointer.hpp"
#include <RenderEngine/RenderHardwareInterface/DriverApi/TextureDescriptor.hpp>

namespace heisenberg::GpuResourceManagement {

struct TexturePool {
    using Descriptor = hw::TextureDescriptor;
    using Handle = hw::Texture;
    static uint64_t bytes(const Descriptor&);
    static bool compatible(const Descriptor& stored, const Descriptor& request);
};

} // namespace heisenberg::GpuResourceManagement
