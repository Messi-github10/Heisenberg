#pragma once
#include <ResourceSystem/Lifetime/ResourcePointer.hpp>
#include <ResourceSystem/Interface/BufferDescriptor.hpp>

namespace heisenberg::resource::gpu {

struct BufferPool {
    using Descriptor = hw::BufferDescriptor;
    using Handle = hw::Buffer;
    static uint64_t bytes(const Descriptor&);
    static bool compatible(const Descriptor& stored, const Descriptor& request);
};

} // namespace heisenberg::resource::gpu
