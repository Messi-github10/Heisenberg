#pragma once

#include "BufferPool.hpp"
#include "TexturePool.hpp"

#include <Resources/Interface/IResourceBackend.hpp>

#include <optional>
#include <map>

namespace heisenberg::resource::gpu {

template <class H> struct Loan {
    H handle;
    uint64_t serial;
    std::optional<hw::Access> previous;
};

struct PoolStats {
    uint64_t idleBytes = 0, waitingBytes = 0, borrowedBytes = 0;
    size_t idle = 0, waiting = 0, borrowed = 0;
};

// Render-thread only. Return a loan with the last submission that uses it.
class ResourcePool {
  public:
    explicit ResourcePool(IResourceBackend& api) : api_(api) {}

    ResourcePool(const ResourcePool&) = delete;
    ResourcePool& operator=(const ResourcePool&) = delete;
    Loan<hw::Buffer> buffer(hw::BufferDescriptor);
    Loan<hw::Texture> texture(hw::TextureDescriptor);

    template <class H> void release(Loan<H> loan, hw::Completion done, hw::Access last) {
        auto& item = items_.at(loan.handle.id());
        if (!item.borrowed || *item.cancelled || item.serial != loan.serial || !done.done.valid() ||
            done.owner != loan.handle.id().owner || done.recording < item.recording) {
            throw std::invalid_argument("Stale loan or unrelated completion");
        }
        item.done = std::move(done);
        item.borrowed = false;
        item.access = last;
    }

    PoolStats collect();
    void close();
    uint64_t trim(uint64_t bytes = UINT64_MAX);

  private:
    struct Item {
        std::variant<hw::Buffer, hw::Texture> handle;
        std::variant<hw::BufferDescriptor, hw::TextureDescriptor> desc;
        uint64_t bytes, serial, recording;
        std::shared_ptr<const bool> cancelled;
        bool borrowed = true;
        bool retiring = false;
        hw::Completion done{};
        std::optional<hw::Access> access;
    };
    template <class Pool> Loan<typename Pool::Handle> acquire(typename Pool::Descriptor);
    std::map<hw::ResourceId, Item> items_;
    IResourceBackend& api_;
    uint64_t serial_ = 0;
};

} // namespace heisenberg::resource::gpu

namespace heisenberg::resource::gpu {
// A graph can only borrow the pool registered for its own driver.
class ResourcePoolLease {
    friend class PoolRegistry;
    std::weak_ptr<ResourcePool> pool_;

    explicit ResourcePoolLease(const std::shared_ptr<ResourcePool>& pool) : pool_(pool) {}

  public:
    ResourcePool& get() const {
        auto pool = pool_.lock();
        if (!pool) {
            throw std::logic_error("Resource pool retired");
        }
        return *pool;
    }
};

class PoolRegistry {
    struct State;
    std::shared_ptr<State> state_;

  public:
    PoolRegistry();
    ResourcePoolLease borrow(IResourceBackend&);
};
} // namespace heisenberg::resource::gpu
