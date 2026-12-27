#include "CommandBufferQueue.hpp"

#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {

Completion CommandBufferQueue::publish(CommandStream& stream, CallbackHandler callback) {
    if (bool(callback.post) != bool(callback.complete)) {
        throw std::invalid_argument("Incomplete RenderHardwareInterface callback pair");
    }
    if (stream.commands().empty()) {
        stream.noop();
    }
    const size_t count = stream.commands().size();
    if (count > ring_.capacity()) {
        throw std::length_error("RenderHardwareInterface batch exceeds queue capacity");
    }
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return closed_ || ring_.capacity() - used_ >= count; });
    if (closed_) {
        throw std::logic_error("RenderHardwareInterface queue closed");
    }
    auto& batch = pending_.emplace_back();
    batch.callback = std::move(callback);
    batch.point = ++point_;
    batch.range = ring_.append(stream.commands());
    used_ += count;
    Completion result{point_, batch.promise.get_future().share()};
    lock.unlock();
    stream.clear();
    changed_.notify_all();
    return result;
}

std::optional<CommandBufferQueue::Batch> CommandBufferQueue::wait() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return closed_ || !pending_.empty(); });
    if (pending_.empty()) {
        return {};
    }
    auto batch = std::move(pending_.front());
    pending_.pop_front();
    return batch;
}

void CommandBufferQueue::release(const Batch& batch) {
    for (auto part : parts(batch)) {
        for (auto& command : part) {
            command.emplace<NoOp>();
        }
    }
    {
        std::lock_guard lock(mutex_);
        used_ -= batch.range.count;
    }
    changed_.notify_all();
}

void CommandBufferQueue::close() {
    {
        std::lock_guard lock(mutex_);
        closed_ = true;
    }
    changed_.notify_all();
}

} // namespace heisenberg::RenderHardwareInterface
