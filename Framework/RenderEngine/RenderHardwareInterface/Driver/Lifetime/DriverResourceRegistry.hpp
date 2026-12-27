#pragma once

#include "InFlightResources.hpp"

#include <Resources/Lifetime/DeferredDeletionQueue.hpp>

#include <typeindex>
#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {

// One manager per driver timeline. All mutations occur on its owner thread.
class DriverResourceRegistry {
  public:
    explicit DriverResourceRegistry(std::function<void(ResourceId)> recycle);

    template <class H, class T> void add(H handle, resource::gpu::ResourcePointer<T> object) {
        if (!handle || !object || !live_.emplace(handle.id(), Entry{typeid(T), std::move(object)}).second) {
            throw std::invalid_argument("Duplicate or invalid GPU resource");
        }
    }

    template <class T, class H> resource::gpu::ResourcePointer<T> get(H handle) const {
        const auto& entry = live_.at(handle.id());
        if (entry.type != typeid(T)) {
            throw std::invalid_argument("Incorrect GPU resource type");
        }
        return std::static_pointer_cast<T>(entry.object);
    }

    bool contains(ResourceId id) const {
        return live_.contains(id);
    }

    void retain(resource::gpu::ResourcePointer<void> resource);
    void retire(ResourceId id, uint64_t point);
    void submitted(uint64_t point);
    void collect(uint64_t completed);
    void abortAfterIdle();

  private:
    struct Entry {
        std::type_index type;
        resource::gpu::ResourcePointer<void> object;
    };

    std::map<ResourceId, Entry> live_;
    InFlightResources::Batch recording_;
    InFlightResources flight_;
    resource::gpu::DeferredDeletionQueue deletions_;
    std::function<void(ResourceId)> recycle_;
};

} // namespace heisenberg::RenderHardwareInterface
