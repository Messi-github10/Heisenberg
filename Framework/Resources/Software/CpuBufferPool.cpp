#include "CpuBufferPool.hpp"

#include <bit>
#include <atomic>
#include <cstring>
#include <list>
#include <mutex>

#include <malloc.h>

namespace heisenberg::resource {
std::span<std::byte> CpuBuffer::writable() {
    if (data_.use_count() != 1) {
        return {};
    }
    return {data_.get(), size};
}

std::shared_ptr<const std::byte> CpuBuffer::slice(size_t offset, size_t length) const {
    if (!data_ || offset > size || length > size - offset) {
        return {};
    }
    return {data_, data_.get() + offset};
}

struct Block {
    Allocation charge;
    size_t alignment;
    void* ptr;
    Deadline returned;

    ~Block() {
        _aligned_free(ptr);
    }
};

struct CpuBufferPool::State {
    std::mutex mutex;
    ResourceBudget budget;
    size_t limit, idle{};
    std::chrono::seconds ttl;
    bool closed{};
    std::stop_source closing;
    std::atomic<size_t> waiters{};
    std::list<std::unique_ptr<Block>> blocks;

    void evict(size_t keep) {
        while (!blocks.empty() && (idle > keep || Clock::now() - blocks.front()->returned >= ttl)) {
            idle -= blocks.front()->charge->bytes;
            blocks.pop_front();
        }
    }

    void recycle(std::unique_ptr<Block> b) noexcept {
        std::lock_guard lock(mutex);
        if (closed || waiters || b->charge->bytes > limit) {
            return;
        }
        b->returned = Clock::now();
        try {
            blocks.push_back(std::move(b));
        } catch (const std::bad_alloc&) {
            return;
        }
        idle += blocks.back()->charge->bytes;
        evict(limit);
    }
};

CpuBufferPool::CpuBufferPool(ResourceBudget budget, size_t limit, std::chrono::seconds ttl)
    : state_(std::make_shared<State>()) {
    state_->budget = std::move(budget);
    state_->limit = limit;
    state_->ttl = ttl;
}

Result<CpuBuffer> CpuBufferPool::borrow(CpuRequest r, const Request& request) {
    if (!std::has_single_bit(r.alignment) || r.alignment > SIZE_MAX / 2 || r.bytes > SIZE_MAX / 2 ||
        r.padding > SIZE_MAX / 2 - r.bytes) {
        return {{}, Error::InvalidRequest};
    }
    auto state = state_;
    r.alignment = std::max(r.alignment, sizeof(void*));
    size_t needed = r.bytes + r.padding;
    bool cache = !r.direct && std::bit_ceil(needed) <= state->limit;
    std::unique_ptr<Block> block;
    {
        std::lock_guard lock(state->mutex);
        if (state->closed) {
            return {{}, Error::Closed};
        }
        if (request.stop.stop_requested()) {
            return {{}, Error::Cancelled};
        }
        if (request.deadline != Deadline{} && Clock::now() >= request.deadline) {
            return {{}, Error::Timeout};
        }
        if (!r.bytes) {
            return {};
        }
        state->evict(state->limit);
        auto best = state->blocks.end();
        if (cache) {
            for (auto i = state->blocks.begin(); i != state->blocks.end(); ++i) {
                if ((*i)->alignment >= r.alignment && (*i)->charge->bytes >= needed &&
                    (best == state->blocks.end() || (*i)->charge->bytes < (*best)->charge->bytes)) {
                    best = i;
                }
            }
        }
        if (best != state->blocks.end()) {
            block = std::move(*best);
            state->blocks.erase(best);
            state->idle -= block->charge->bytes;
        }
    }
    if (!block) {
        size_t capacity = cache ? std::bit_ceil(needed) : needed;
        Request immediate = request;
        immediate.deadline = {};
        auto room = state->budget.reserve({{Domain{}, capacity}}, immediate);
        if (room.error == Error::WouldBlock) {
            struct Waiting {
                State& pool;

                explicit Waiting(State& s) : pool(s) {
                    ++pool.waiters;
                }

                ~Waiting() {
                    --pool.waiters;
                }
            } waiting(*state);

            trim();
            std::stop_source interrupted;
            auto wake = [&] { interrupted.request_stop(); };
            std::stop_callback caller(request.stop, wake);
            std::stop_callback shutdown(state->closing.get_token(), wake);
            Request pending = request;
            pending.stop = interrupted.get_token();
            room = state->budget.reserve({{Domain{}, capacity}}, pending);
            if (state->closing.stop_requested()) {
                return {{}, Error::Closed};
            }
        }
        if (!room) {
            return {{}, room.error};
        }
        block = std::make_unique<Block>();
        block->ptr = _aligned_malloc(capacity, r.alignment);
        if (!block->ptr) {
            return {{}, Error::CreationFailed};
        }
        block->alignment = r.alignment;
        block->charge = room.value.commit({}, capacity);
    }
    CpuBuffer result;
    result.size = r.bytes;
    result.id = block->charge->id;
    result.capacity = block->charge->bytes;
    result.alignment = block->alignment;
    auto* ptr = static_cast<std::byte*>(block->ptr);
    if (r.zero) {
        std::memset(ptr, 0, r.bytes);
    }
    std::memset(ptr + r.bytes, 0, r.padding);
    result.data_ = {ptr, [state, cache, b = std::move(block)](std::byte*) mutable {
                        if (cache) {
                            state->recycle(std::move(b));
                        } else {
                            b.reset();
                        }
                    }};
    std::lock_guard lock(state->mutex);
    if (state->closed) {
        return {{}, Error::Closed};
    }
    if (request.stop.stop_requested()) {
        return {{}, Error::Cancelled};
    }
    if (request.deadline != Deadline{} && Clock::now() >= request.deadline) {
        return {{}, Error::Timeout};
    }
    return {std::move(result)};
}

size_t CpuBufferPool::trim(size_t keep) {
    std::lock_guard lock(state_->mutex);
    auto before = state_->idle;
    state_->evict(keep);
    return before - state_->idle;
}

size_t CpuBufferPool::idleBytes() const {
    std::lock_guard lock(state_->mutex);
    return state_->idle;
}

void CpuBufferPool::close() {
    state_->closing.request_stop();
    std::lock_guard lock(state_->mutex);
    state_->closed = true;
    state_->evict(0);
}
} // namespace heisenberg::resource
