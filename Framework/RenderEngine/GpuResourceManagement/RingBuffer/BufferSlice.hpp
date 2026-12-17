#pragma once
#include "../ResourceLifetime/ResourcePointer.hpp"

namespace heisenberg::GpuResourceManagement {

struct BufferSlice {
    hw::Buffer buffer;
    uint64_t offset, size, batch;
    bool operator==(const BufferSlice&) const = default;
};

} // namespace heisenberg::GpuResourceManagement
