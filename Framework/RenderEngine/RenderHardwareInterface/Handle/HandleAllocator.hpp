#pragma once
#include "HandleDebug.hpp"
#include "HandleTypes.hpp"
#include <vector>
#include <mutex>

namespace heisenberg::RenderHardwareInterface {

class HandleAllocator {
public:
    HandleAllocator();
    uint64_t owner() const { return owner_; }
    template<Kind K> Handle<K> reserve(std::string name = {}) {
        return Handle<K>(allocate(K, std::move(name)));
    }
    bool valid(ResourceId id) const;
    void check(ResourceId id);
    void close(ResourceId id);
    void recycle(ResourceId id);
    HandleDebug debug() const;

private:
    friend class DriverApi;
    void reopen(ResourceId id);
    ResourceId allocate(Kind kind, std::string name);
    struct Slot { ResourceId id; bool closed = false; };
    bool matches(ResourceId id) const;
    const uint64_t owner_;
    mutable std::mutex mutex_;
    std::vector<Slot> slots_;
    std::vector<uint32_t> free_;
    HandleDebug debug_;
};

} // namespace heisenberg::RenderHardwareInterface
