#pragma once

#include "DriverTypes.hpp"

#include <memory>

namespace heisenberg::RenderHardwareInterface {

enum class HostAccess { None, Upload, Readback };

struct BufferDescriptor {
    uint64_t size;
    Usage usage;
    uint64_t alignment = 1;
    HostAccess host = HostAccess::None;
    bool dedicated = false;
};

struct Upload {
    Buffer target;
    std::shared_ptr<const Bytes> data;
    uint64_t offset = 0;
};

struct Readback {
    Buffer source;
    std::shared_ptr<Bytes> data;
    uint64_t size, offset = 0;
};

struct CopyBuffer {
    Buffer source, target;
    uint64_t size, srcOffset = 0, dstOffset = 0;
};

} // namespace heisenberg::RenderHardwareInterface
