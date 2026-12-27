#include "RingBufferTracker.hpp"

#include <algorithm>
#include <stdexcept>

namespace heisenberg::resource::gpu {

RingBufferTracker::Entry& RingBufferTracker::open(BufferSlice s) {
    auto it = std::ranges::find(entries_, s, &Entry::slice);
    if (it == entries_.end() || it->cancelled || it->completion.done.valid()) {
        throw std::invalid_argument("Unknown or closed ring slice");
    }
    return *it;
}

void RingBufferTracker::track(BufferSlice slice, uint64_t recording) {
    entries_.push_back({slice, recording});
}

void RingBufferTracker::submit(BufferSlice slice, hw::Completion point) {
    auto& e = open(slice);
    if (!point.done.valid() || point.owner != slice.buffer.id().owner || point.recording != e.recording) {
        throw std::invalid_argument("Ring submission mismatch");
    }
    e.completion = std::move(point);
}

void RingBufferTracker::collect() {
    while (!entries_.empty()) {
        auto& e = entries_.front();
        if (!e.cancelled) {
            if (!e.completion.done.valid() || !e.completion.ready()) {
                break;
            }
            e.completion.wait();
        }
        entries_.pop_front();
    }
}

} // namespace heisenberg::resource::gpu
