#pragma once

#include "StreamingRequest.hpp"

#include <map>

#include <Resources/Interface/IResourceBackend.hpp>

namespace heisenberg::resource::gpu {

class ResidencyCache {
  public:
    explicit ResidencyCache(IResourceBackend& api) : api_(api) {}

    ResidencyCache(const ResidencyCache&) = delete;
    ResidencyCache& operator=(const ResidencyCache&) = delete;
    Pin find(const ContentKey&, int64_t priority, bool rebuildable);
    Pin insert(Resident, int64_t priority, bool rebuildable);
    void supersede(const ContentKey&);
    uint64_t evictable() const;
    uint64_t evict(uint64_t target, bool shutdown = false);

    size_t size() const {
        return items_.size();
    }

  private:
    struct Entry {
        Pin pin;
        int64_t priority;
        uint64_t lastUse;
        bool rebuildable, stale = false;
    };

    IResourceBackend& api_;
    std::map<ContentKey, Entry> items_;
    uint64_t clock_ = 0;
};

} // namespace heisenberg::resource::gpu
