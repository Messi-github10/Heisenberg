#include "DriverResourceRegistry.hpp"

#include <utility>

namespace heisenberg::RenderHardwareInterface {

DriverResourceRegistry::DriverResourceRegistry(std::function<void(ResourceId)> recycle)
    : recycle_(std::move(recycle)) {
    if (!recycle_) {
        throw std::invalid_argument("Missing handle recycler");
    }
}

void DriverResourceRegistry::retain(resource::gpu::ResourcePointer<void> resource) {
    recording_.push_back(std::move(resource));
}

void DriverResourceRegistry::retire(ResourceId id, uint64_t point) {
    auto& entry = live_.at(id);
    retain(entry.object);
    deletions_.defer(
        point, [weak = std::weak_ptr(entry.object)] { return weak.expired(); },
        [recycle = recycle_, id] { recycle(id); }
    );
    live_.erase(id);
}

void DriverResourceRegistry::submitted(uint64_t point) {
    flight_.submit(point, std::exchange(recording_, {}));
}

void DriverResourceRegistry::collect(uint64_t completed) {
    flight_.collect(completed);
    deletions_.collect(completed);
}

void DriverResourceRegistry::abortAfterIdle() {
    recording_.clear();
    live_.clear();
    collect(UINT64_MAX);
}

} // namespace heisenberg::RenderHardwareInterface
