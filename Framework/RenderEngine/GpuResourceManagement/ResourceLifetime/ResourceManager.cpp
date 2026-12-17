#include "ResourceManager.hpp"
#include <utility>

namespace heisenberg::GpuResourceManagement {

ResourceManager::ResourceManager(std::function<void(hw::ResourceId)> recycle)
    : recycle_(std::move(recycle)) {
    if (!recycle_) throw std::invalid_argument("Missing handle recycler");
}

void ResourceManager::retain(ResourcePointer<void> resource) {
    recording_.push_back(std::move(resource));
}

void ResourceManager::retire(hw::ResourceId id, uint64_t point) {
    auto& entry = live_.at(id);
    retain(entry.object);
    deletions_.defer(point, [weak = std::weak_ptr(entry.object)] { return weak.expired(); },
                     [recycle = recycle_, id] { recycle(id); });
    live_.erase(id);
}

void ResourceManager::submitted(uint64_t point) {
    flight_.submit(point, std::exchange(recording_, {}));
}

void ResourceManager::collect(uint64_t completed) {
    flight_.collect(completed);
    deletions_.collect(completed);
}

void ResourceManager::abortAfterIdle() {
    recording_.clear();
    live_.clear();
    collect(UINT64_MAX);
}

} // namespace heisenberg::GpuResourceManagement
