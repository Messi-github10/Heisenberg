#pragma once
#include "../ResourceLifetime/ResourcePointer.hpp"
#include <RenderEngine/RenderHardwareInterface/DriverApi/BufferDescriptor.hpp>

namespace heisenberg::GpuResourceManagement {

struct BufferPool {
    using Descriptor = hw::BufferDescriptor;
    using Handle = hw::Buffer;
    static uint64_t bytes(const Descriptor&);
    static bool compatible(const Descriptor& stored, const Descriptor& request);
};

} // namespace heisenberg::GpuResourceManagement
