#pragma once
#include "BufferSlice.hpp"
#include <RenderEngine/RenderHardwareInterface/DriverApi/Synchronization.hpp>
#include <deque>

namespace heisenberg::GpuResourceManagement {

class RingBufferTracker {
public:
    struct Entry {
        BufferSlice slice;
        uint64_t recording;
        hw::Completion completion{};
        bool cancelled = false;
        std::shared_ptr<const bool> uploadCancelled;
    };
    Entry& open(BufferSlice);
    void track(BufferSlice slice, uint64_t recording);
    void submit(BufferSlice, hw::Completion);
    void collect();
    bool empty() const { return entries_.empty(); }
    uint64_t oldest() const { return entries_.front().slice.offset; }
private:
    std::deque<Entry> entries_;
};

} // namespace heisenberg::GpuResourceManagement
