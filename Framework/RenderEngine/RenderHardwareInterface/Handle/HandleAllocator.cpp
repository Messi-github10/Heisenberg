#include "HandleAllocator.hpp"

#include <atomic>
#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {

static std::atomic<uint64_t> nextOwner{1};

HandleAllocator::HandleAllocator() : owner_(nextOwner++) {}

ResourceId HandleAllocator::allocate(Kind kind, std::string name) {
    std::lock_guard lock(mutex_);
    if (free_.empty()) {
        if (slots_.size() >= UINT32_MAX) {
            throw std::overflow_error("RenderHardwareInterface handle capacity");
        }
        free_.push_back(static_cast<uint32_t>(slots_.size()));
        slots_.push_back({});
    }
    auto index = free_.back();
    auto& slot = slots_[index];
    ResourceId id{owner_, index, slot.id.generation + 1, kind};
    debug_.live.emplace(id, std::move(name));
    free_.pop_back();
    slot = {id, false};
    ++debug_.allocated;
    return id;
}

bool HandleAllocator::matches(ResourceId id) const {
    return id.owner == owner_ && id.slot < slots_.size() && slots_[id.slot].id == id;
}

bool HandleAllocator::valid(ResourceId id) const {
    std::lock_guard lock(mutex_);
    return matches(id) && !slots_[id.slot].closed;
}

void HandleAllocator::describe(ResourceInfo info) {
    std::lock_guard lock(mutex_);
    slots_.at(info.id.slot).info = std::make_shared<const ResourceInfo>(std::move(info));
}

bool HandleAllocator::pinned(ResourceId id) const {
    std::lock_guard lock(mutex_);
    return matches(id) && slots_[id.slot].info.use_count() > 1;
}

std::shared_ptr<const ResourceInfo> HandleAllocator::acquire(ResourceId id) const {
    std::lock_guard lock(mutex_);
    if (!matches(id) || slots_[id.slot].closed || !slots_[id.slot].info) {
        throw std::invalid_argument("Unavailable resource " + debug_.describe(id));
    }
    return slots_[id.slot].info;
}

void HandleAllocator::check(ResourceId id) {
    std::lock_guard lock(mutex_);
    if (!matches(id) || slots_[id.slot].closed) {
        ++debug_.invalid;
        throw std::invalid_argument(debug_.describe(id));
    }
}

void HandleAllocator::close(ResourceId id) {
    std::lock_guard lock(mutex_);
    if (!matches(id) || slots_[id.slot].closed) {
        ++debug_.duplicateClose;
        throw std::invalid_argument(
            "Invalid or closed RenderHardwareInterface handle " + debug_.describe(id)
        );
    }
    if (slots_[id.slot].info.use_count() > 1) {
        throw std::logic_error("Resource held by a command list: " + debug_.describe(id));
    }
    slots_[id.slot].closed = true;
}

// A cancelled creation never reached the backend. Previously captured lists
// will reject its generation during replay, even if the slot has been reused.
void HandleAllocator::discard(ResourceId id) {
    {
        std::lock_guard lock(mutex_);
        slots_.at(id.slot).closed = true;
    }
    recycle(id);
}

void HandleAllocator::reopen(ResourceId id) {
    std::lock_guard lock(mutex_);
    slots_.at(id.slot).closed = false;
}

void HandleAllocator::recycle(ResourceId id) {
    std::lock_guard lock(mutex_);
    if (!matches(id) || !slots_[id.slot].closed || !debug_.live.erase(id)) {
        throw std::logic_error("RenderHardwareInterface handle not pending retirement");
    }
    ++debug_.recycled;
    slots_[id.slot].info.reset();
    slots_[id.slot].id.owner = 0;
    if (id.generation != UINT32_MAX) {
        free_.push_back(id.slot);
    }
}

HandleDebug HandleAllocator::debug() const {
    std::lock_guard lock(mutex_);
    return debug_;
}

} // namespace heisenberg::RenderHardwareInterface
