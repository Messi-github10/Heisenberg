#include "RingBuffer.hpp"
#include <algorithm>
#include <bit>

namespace heisenberg::GpuResourceManagement {

RingBuffer::RingBuffer(hw::DriverApi& api, uint64_t capacity, hw::Usage usage)
    : api_(api), capacity_(capacity) {
    if (!capacity || hw::has(usage, hw::Usage::Sampled)) throw std::invalid_argument("Invalid ring");
    if (hw::has(usage, hw::Usage::Uniform)) alignment_ = api.capabilities().uniformAlignment;
    if (hw::has(usage, hw::Usage::Storage)) alignment_ = std::max(alignment_, api.capabilities().storageAlignment);
    buffer_ = api.createBuffer({capacity, usage | hw::Usage::CopyDst, alignment_}, "Dynamic ring");
}

std::optional<BufferSlice> RingBuffer::allocate(uint64_t size, uint64_t alignment) {
    if (!api_.valid(buffer_.id())) throw std::logic_error("Ring unavailable");
    if (!size || !std::has_single_bit(alignment)) throw std::invalid_argument("Invalid slice");
    collect();
    alignment = std::max(alignment, alignment_);
    uint64_t tail = tracker_.empty() ? 0 : tracker_.oldest();
    uint64_t end = !tracker_.empty() && head_ <= tail ? tail : capacity_;
    uint64_t padding = (0 - head_) & (alignment - 1);
    uint64_t offset;
    if (padding <= end - head_ && size <= end - head_ - padding) offset = head_ + padding;
    else if (head_ > tail && size <= tail) offset = 0;
    else return {};
    BufferSlice slice{buffer_, offset, size, ++batch_};
    tracker_.track(slice, api_.recording());
    head_ = offset + size;
    return slice;
}

void RingBuffer::write(BufferSlice s, std::shared_ptr<const hw::Bytes> data) {
    auto& entry = tracker_.open(s);
    if (entry.recording != api_.recording() || !data || data->size() != s.size)
        throw std::invalid_argument("Invalid ring write");
    entry.uploadCancelled = api_.cancellationFlag();
    api_.upload({buffer_, std::move(data), s.offset});
}

void RingBuffer::commit(BufferSlice s, hw::Completion point) {
    tracker_.submit(s, std::move(point));
}

void RingBuffer::cancel(BufferSlice s) {
    auto& entry = tracker_.open(s);
    if (entry.uploadCancelled && !*entry.uploadCancelled)
        throw std::logic_error("Cancel the recorded upload batch first");
    entry.cancelled = true;
    collect();
}

void RingBuffer::collect() {
    tracker_.collect();
    if (tracker_.empty()) head_ = 0;
}

void RingBuffer::close() {
    collect();
    if (!tracker_.empty()) throw std::logic_error("Ring still in use");
    if (buffer_ && api_.valid(buffer_.id())) api_.destroy(buffer_);
}

} // namespace heisenberg::GpuResourceManagement
