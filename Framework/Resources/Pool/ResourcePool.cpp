#include "ResourcePool.hpp"

namespace heisenberg::resource::gpu {

PoolStats ResourcePool::collect() {
    PoolStats result;
    for (auto it = items_.begin(); it != items_.end();) {
        auto& current = it->second;
        if (current.retiring && current.recording == api_.recording()) {
            ++it;
            continue;
        }
        if (!api_.valid(it->first)) {
            it = items_.erase(it); // Cancelled creation
            continue;
        }
        auto& item = (it++)->second;
        if (*item.cancelled) {
            item.retiring = false;
            item.borrowed = false;
        }
        if (item.done.done.valid() && item.done.ready()) {
            item.done.wait();
            item.done = {};
        }
        if (item.borrowed) {
            ++result.borrowed;
            result.borrowedBytes += item.bytes;
        } else if (
            item.done.done.valid() || std::visit([&](auto h) { return api_.pinned(h.id()); }, item.handle)
        ) {
            ++result.waiting;
            result.waitingBytes += item.bytes;
        } else {
            ++result.idle;
            result.idleBytes += item.bytes;
        }
    }
    return result;
}

template <class Pool> Loan<typename Pool::Handle> ResourcePool::acquire(typename Pool::Descriptor d) {
    auto bytes = Pool::bytes(d);
    collect();
    Item* best = nullptr;
    for (auto& [id, item] : items_) {
        auto* desc = std::get_if<typename Pool::Descriptor>(&item.desc);
        if (desc && !item.retiring && !item.borrowed && !item.done.done.valid() && !api_.pinned(id) &&
            Pool::compatible(*desc, d) && (!best || item.bytes < best->bytes)) {
            best = &item;
        }
    }
    if (best) {
        best->cancelled = api_.cancellationFlag();
        best->borrowed = true;
        best->serial = ++serial_;
        best->recording = api_.recording();
        return {std::get<typename Pool::Handle>(best->handle), serial_, best->access};
    }
    typename Pool::Handle handle;
    if constexpr (std::is_same_v<Pool, BufferPool>) {
        handle = api_.createBuffer(d, "Pool buffer");
    } else {
        handle = api_.createTexture(d, "Pool texture");
    }
    items_.emplace(handle.id(), Item{handle, d, bytes, ++serial_, api_.recording(), api_.cancellationFlag()});
    return {handle, serial_, {}};
}

Loan<hw::Buffer> ResourcePool::buffer(hw::BufferDescriptor d) {
    return acquire<BufferPool>(d);
}

Loan<hw::Texture> ResourcePool::texture(hw::TextureDescriptor d) {
    return acquire<TexturePool>(d);
}

uint64_t ResourcePool::trim(uint64_t bytes) {
    collect();
    uint64_t released = 0;
    for (auto it = items_.begin(); it != items_.end() && released < bytes && api_.remaining();) {
        auto& item = it->second;
        if (item.retiring || item.borrowed || item.done.done.valid() || api_.pinned(it->first)) {
            ++it;
            continue;
        }
        auto flag = api_.cancellationFlag();
        api_.destroy(it->first);
        item.cancelled = std::move(flag);
        item.retiring = true;
        item.recording = api_.recording();
        released += item.bytes;
        ++it;
    }
    return released;
}

void ResourcePool::close() {
    if (!api_.idle()) {
        throw std::logic_error("Close pool between render batches");
    }
    if (collect().borrowed) {
        throw std::logic_error("Outstanding pool loans");
    }
    for (auto& [id, item] : items_) {
        if (item.done.done.valid()) {
            item.done.wait();
        }
    }
    while (trim()) {
        api_.submit().wait();
    }
    if (!items_.empty()) {
        throw std::logic_error("Command lists still hold pool resources");
    }
}

} // namespace heisenberg::resource::gpu

#include <mutex>

namespace heisenberg::resource::gpu {
struct PoolRegistry::State {
    std::mutex mutex;
    std::map<IResourceBackend*, std::shared_ptr<ResourcePool>> pools;
};

PoolRegistry::PoolRegistry() : state_(std::make_shared<State>()) {}

ResourcePoolLease PoolRegistry::borrow(IResourceBackend& backend) {
    std::lock_guard lock(state_->mutex);
    if (auto it = state_->pools.find(&backend); it != state_->pools.end()) {
        return ResourcePoolLease(it->second);
    }
    if (backend.registration_) {
        throw std::logic_error("Backend bound to another resource system");
    }
    auto pool = std::make_shared<ResourcePool>(backend);

    // Driver teardown releases its handle table. Remove the corresponding
    // pool metadata without issuing commands against a stopped queue.
    struct Registration {
        std::weak_ptr<State> owner;
        IResourceBackend* backend;

        ~Registration() {
            if (auto registry = owner.lock()) {
                std::lock_guard lock(registry->mutex);
                registry->pools.erase(backend);
            }
        }
    };

    auto registration = std::make_shared<Registration>();
    state_->pools.emplace(&backend, pool);
    registration->owner = state_;
    registration->backend = &backend;
    backend.registration_ = std::move(registration);
    return ResourcePoolLease(pool);
}
} // namespace heisenberg::resource::gpu
