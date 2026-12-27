#pragma once

#include "CircularBuffer.hpp"

#include <Resources/Interface/CallbackHandler.hpp>

#include <mutex>
#include <condition_variable>
#include <deque>
#include <optional>
#include <atomic>

namespace heisenberg::RenderHardwareInterface {

class CommandBufferQueue {
  public:
    struct Batch {
        CommandRange range;
        uint64_t point;
        std::promise<void> promise;
        CallbackHandler callback;
    };

    explicit CommandBufferQueue(size_t capacity) : ring_(capacity) {}

    Completion publish(CommandStream&, CallbackHandler = {});
    std::optional<Batch> wait();

    auto parts(const Batch& batch) {
        return ring_.split(batch.range);
    }

    void release(const Batch&);
    void close();

    bool closed() const {
        return closed_.load();
    }

  private:
    CircularBuffer ring_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Batch> pending_;
    size_t used_ = 0;
    uint64_t point_ = 0;
    std::atomic_bool closed_ = false;
};

} // namespace heisenberg::RenderHardwareInterface
