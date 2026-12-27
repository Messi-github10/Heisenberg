#include "TransientAllocator.hpp"

#include <map>
#include <set>
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace heisenberg::RenderGraph {

namespace {
bool compatible(const TransientResource& a, const TransientResource& b) {
    if (!a.allowAlias || !b.allowAlias || a.reuseClass != b.reuseClass ||
        a.descriptor.index() != b.descriptor.index()) {
        return false;
    }
    if (auto* d = std::get_if<hw::BufferDescriptor>(&a.descriptor)) {
        auto& e = std::get<hw::BufferDescriptor>(b.descriptor);
        return !d->dedicated && !e.dedicated && d->host == e.host;
    }
    auto& x = std::get<hw::TextureDescriptor>(a.descriptor);
    auto& y = std::get<hw::TextureDescriptor>(b.descriptor);
    return !x.dedicated && !y.dedicated && x.format == y.format && (x.size.depth > 1) == (y.size.depth > 1);
}
} // namespace

AliasingPlan TransientAllocator::plan(
    std::span<const TransientResource> requests,
    std::span<const PassDependency> dependencies
) {
    std::map<uint32_t, std::set<uint32_t>> edges, ancestors;
    std::map<uint32_t, size_t> degree, rank;
    for (auto [src, dst] : dependencies) {
        degree.try_emplace(src, 0);
        if (edges[src].insert(dst).second) {
            ++degree[dst];
        }
    }
    std::map<uint32_t, const TransientResource*> byId;
    std::vector<const TransientResource*> sorted;
    for (auto& r : requests) {
        if (!r.size || !r.memoryTypes || !std::has_single_bit(r.alignment) ||
            !byId.emplace(r.id, &r).second) {
            throw std::invalid_argument("Invalid transient requirements");
        }
        if (auto* b = std::get_if<hw::BufferDescriptor>(&r.descriptor)) {
            if (resource::gpu::BufferPool::bytes(*b) > r.size || b->alignment > r.alignment) {
                throw std::invalid_argument("Insufficient buffer storage");
            }
        } else {
            resource::gpu::TexturePool::bytes(std::get<hw::TextureDescriptor>(r.descriptor));
        }
        degree.try_emplace(r.first, 0);
        degree.try_emplace(r.last, 0);
        sorted.push_back(&r);
    }
    std::set<uint32_t> ready;
    for (auto [pass, count] : degree) {
        if (!count) {
            ready.insert(pass);
        }
    }
    while (!ready.empty()) {
        auto pass = *ready.begin();
        ready.erase(ready.begin());
        rank[pass] = rank.size();
        for (auto next : edges[pass]) {
            ancestors[next].insert(pass);
            ancestors[next].insert(ancestors[pass].begin(), ancestors[pass].end());
            if (!--degree[next]) {
                ready.insert(next);
            }
        }
    }
    if (rank.size() != degree.size()) {
        throw std::invalid_argument("Cyclic pass graph");
    }
    std::ranges::sort(sorted, [&](auto a, auto b) {
        return std::pair{rank.at(a->first), a->id} < std::pair{rank.at(b->first), b->id};
    });
    AliasingPlan result;
    for (auto* r : sorted) {
        if (r->first != r->last && !ancestors[r->last].contains(r->first)) {
            throw std::invalid_argument("Unordered resource lifetime");
        }
        uint32_t index = 0;
        for (; index < result.groups.size(); ++index) {
            auto& group = result.groups[index];
            auto* prev = byId.at(group.occupants.back());
            if (!(r->memoryTypes & group.memoryTypes) || !compatible(*prev, *r) ||
                !ancestors[r->first].contains(prev->last)) {
                continue;
            }
            result.switches.push_back({prev->id, r->id, {prev->last, r->first}});
            break;
        }
        if (index == result.groups.size()) {
            result.groups.push_back({0, 1, r->memoryTypes, {}});
        }
        auto& group = result.groups[index];
        group.occupants.push_back(r->id);
        group.memoryTypes &= r->memoryTypes;
        group.size = std::max(group.size, r->size);
        group.alignment = std::max(group.alignment, r->alignment);
        // Each group is a separate allocation. Its members fully overlap at byte zero.
        result.bindings.push_back({r->id, index, 0});
    }
    return result;
}

} // namespace heisenberg::RenderGraph
