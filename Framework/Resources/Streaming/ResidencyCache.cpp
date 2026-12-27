#include "ResidencyCache.hpp"

#include <algorithm>
#include <tuple>

namespace heisenberg::resource::gpu {

Pin ResidencyCache::find(const ContentKey& key, int64_t priority, bool rebuildable) {
    auto it = items_.find(key);
    if (it == items_.end() || it->second.stale) {
        return {};
    }
    auto& e = it->second;
    e.rebuildable &= rebuildable;
    e.lastUse = ++clock_;
    e.priority = std::max(e.priority, priority);
    return e.pin;
}

Pin ResidencyCache::insert(Resident resident, int64_t priority, bool rebuildable) {
    auto pin = std::make_shared<Resident>(std::move(resident));
    if (!items_.emplace(pin->key, Entry{pin, priority, ++clock_, rebuildable}).second) {
        throw std::logic_error("Duplicate GPU cache entry");
    }
    return pin;
}

void ResidencyCache::supersede(const ContentKey& key) {
    for (auto& [other, entry] : items_) {
        if (other.asset == key.asset && other.version < key.version) {
            entry.stale = true;
        }
    }
}

uint64_t ResidencyCache::evictable() const {
    uint64_t total = 0;
    for (auto& [key, e] : items_) {
        if (e.pin.use_count() == 1 && !api_.pinned(e.pin->texture.id()) && (e.rebuildable || e.stale)) {
            total += e.pin->bytes;
        }
    }
    return total;
}

uint64_t ResidencyCache::evict(uint64_t target, bool shutdown) {
    using Iterator = decltype(items_)::iterator;
    std::vector<Iterator> candidates;
    for (auto it = items_.begin(); it != items_.end(); ++it) {
        auto& e = it->second;
        if (e.pin.use_count() == 1 && !api_.pinned(e.pin->texture.id()) &&
            (shutdown || e.rebuildable || e.stale)) {
            candidates.push_back(it);
        }
    }
    std::ranges::sort(candidates, {}, [](Iterator it) {
        auto& e = it->second;
        return std::tuple{!e.stale, e.priority, e.lastUse};
    });
    uint64_t released = 0;
    for (auto it : candidates) {
        auto& e = it->second;
        if (!api_.remaining() || (released >= target && !e.stale)) {
            break;
        }
        api_.destroy(e.pin->texture.id());
        released += e.pin->bytes;
        items_.erase(it);
    }
    return released;
}

} // namespace heisenberg::resource::gpu
