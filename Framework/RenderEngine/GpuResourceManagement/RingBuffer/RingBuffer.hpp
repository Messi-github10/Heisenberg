#pragma once
#include "RingBufferTracker.hpp"
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#include <optional>

namespace heisenberg::GpuResourceManagement {

class RingBuffer {
public:
    RingBuffer(hw::DriverApi&, uint64_t capacity, hw::Usage usage);
    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;
    std::optional<BufferSlice> allocate(uint64_t size, uint64_t alignment = 1);
    void write(BufferSlice, std::shared_ptr<const hw::Bytes>);
    void commit(BufferSlice, hw::Completion);
    void cancel(BufferSlice);
    void collect();
    void close();
private:
    hw::DriverApi& api_;
    hw::Buffer buffer_;
    RingBufferTracker tracker_;
    uint64_t capacity_, alignment_ = 1, head_ = 0, batch_ = 0;
};

} // namespace heisenberg::GpuResourceManagement
