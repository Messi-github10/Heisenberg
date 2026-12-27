#include "MemoryBudget.hpp"

#include <map>
#include <stdexcept>

namespace heisenberg::resource::gpu {

std::vector<HeapBudget> MemoryBudget::update(
    const AllocationStats& stats,
    std::span<const Reclaimable> available,
    std::span<const ExternalUsage> external
) {
    if (available.size() != stats.heaps.size()) {
        throw std::invalid_argument("GPU heap count mismatch");
    }
    std::vector<uint64_t> bytes(available.size());
    std::map<uint64_t, ExternalUsage> seen;
    for (auto e : external) {
        if (e.heap >= bytes.size()) {
            throw std::invalid_argument("Unknown heap");
        }
        auto [it, inserted] = seen.emplace(e.identity, e);
        if (!inserted) {
            if (e.heap != it->second.heap || e.bytes != it->second.bytes) {
                throw std::invalid_argument("Inconsistent shared allocation");
            }
            continue;
        }
        if (UINT64_MAX - bytes[e.heap] < e.bytes) {
            throw std::overflow_error("External heap bytes");
        }
        bytes[e.heap] += e.bytes;
    }
    previous_.resize(available.size());
    std::vector<HeapBudget> result;
    for (size_t i = 0; i < available.size(); ++i) {
        auto& heap = stats.heaps[i];
        auto [idle, evictable] = available[i];
        auto plan = policy_.evaluate(previous_[i], heap.usage, heap.budget, idle, evictable);
        result.push_back({heap, bytes[i], available[i], plan});
        previous_[i] = plan.pressure;
    }
    return result;
}

} // namespace heisenberg::resource::gpu
