#pragma once
#include <ResourceSystem/Lifetime/ResourcePointer.hpp>
#include <ResourceSystem/Interface/TextureDescriptor.hpp>

namespace heisenberg::resource::gpu {

struct TexturePool {
    using Descriptor = hw::TextureDescriptor;
    using Handle = hw::Texture;
    static uint64_t bytes(const Descriptor&);
    static bool compatible(const Descriptor& stored, const Descriptor& request);
};

} // namespace heisenberg::resource::gpu
