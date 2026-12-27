#pragma once
#include <ResourceSystem/Lifetime/ResourcePointer.hpp>

namespace heisenberg::resource::gpu {

struct BufferSlice {
    hw::Buffer buffer;
    uint64_t offset, size, batch;
    bool operator==(const BufferSlice&) const = default;
};

} // namespace heisenberg::resource::gpu
