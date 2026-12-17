#pragma once
#include "InFlightResources.hpp"
#include "DeferredDeletionQueue.hpp"
#include <typeindex>
#include <stdexcept>

namespace heisenberg::GpuResourceManagement {

// One manager per driver timeline. All mutations occur on its owner thread.
class ResourceManager {
public:
    explicit ResourceManager(std::function<void(hw::ResourceId)> recycle);
    template<class H, class T> void add(H handle, ResourcePointer<T> object) {
        if (!handle || !object || !live_.emplace(handle.id(), Entry{typeid(T), std::move(object)}).second)
            throw std::invalid_argument("Duplicate or invalid GPU resource");
    }
    template<class T, class H> ResourcePointer<T> get(H handle) const {
        const auto& entry = live_.at(handle.id());
        if (entry.type != typeid(T)) throw std::invalid_argument("Incorrect GPU resource type");
        return std::static_pointer_cast<T>(entry.object);
    }
    bool contains(hw::ResourceId id) const { return live_.contains(id); }
    void retain(ResourcePointer<void> resource);
    void retire(hw::ResourceId id, uint64_t point);
    void submitted(uint64_t point);
    void collect(uint64_t completed);
    void abortAfterIdle();
private:
    struct Entry { std::type_index type; ResourcePointer<void> object; };
    std::map<hw::ResourceId, Entry> live_;
    InFlightResources::Batch recording_;
    InFlightResources flight_;
    DeferredDeletionQueue deletions_;
    std::function<void(hw::ResourceId)> recycle_;
};

} // namespace heisenberg::GpuResourceManagement
