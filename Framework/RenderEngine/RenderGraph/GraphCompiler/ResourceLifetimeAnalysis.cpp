#include "ResourceLifetimeAnalysis.hpp"

#include <map>
#include <tuple>

namespace heisenberg::RenderGraph {

namespace {
void addBytes(uint64_t& total, uint64_t bytes) {
    if (bytes > UINT64_MAX - total) {
        throw std::overflow_error("Graph memory estimate overflow");
    }
    total += bytes;
}
} // namespace

AllocationPlan
ResourceLifetimeAnalysis::analyze(const DependencyGraph& graph, std::span<const PassNode> order) {
    AllocationPlan result;
    auto& lives = result.lifetimes;
    lives.resize(graph.nodes().size());
    for (NodeId i = 0; i < lives.size(); ++i) {
        const auto& n = graph.nodes()[i];
        lives[i].root = n.inPlace ? lives[n.previous].root : i;
    }
    for (uint32_t i = 0; i < order.size(); ++i) {
        for (auto& a : order[i].accesses) {
            lives[a.node].touch(i);
            if (a.state == hw::Access::ComputeReadWrite) {
                lives[graph.nodes()[a.node].previous].touch(i);
            }
        }
    }
    for (auto n : graph.outputs()) {
        lives[n].output = true;
        lives[n].touch(uint32_t(order.size()));
    }

    // Collapse in-place updates into one physical interval without losing the version intervals.
    auto roots = lives;
    for (auto& l : lives) {
        if (l.live()) {
            auto& root = roots[l.root];
            root.touch(l.first);
            root.touch(l.last);
        }
    }
    std::vector<TransientResource> transient;
    std::vector<PassDependency> chain;
    for (uint32_t i = 0; i < order.size(); ++i) {
        chain.push_back({i, i + 1});
    }
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, hw::Format, hw::Usage>, uint32_t> classes;
    for (NodeId n = 0; n < roots.size(); ++n) {
        auto& life = roots[n];
        if (!life.live() || life.root != n) {
            continue;
        }
        const auto& d = graph.desc(n);
        if (d.source != Source::Transient) {
            continue;
        }
        uint64_t bytes, alignment = 1;
        uint32_t reuseClass = 0;
        if (auto* b = std::get_if<hw::BufferDescriptor>(&d.spec)) {
            bytes = gpu::BufferPool::bytes(*b);
            alignment = b->alignment;
        } else {
            auto& t = std::get<hw::TextureDescriptor>(d.spec);
            bytes = gpu::TexturePool::bytes(t);
            auto key = std::tuple{t.size.width, t.size.height, t.size.depth, t.levels, t.format, t.usage};
            reuseClass = classes.try_emplace(key, uint32_t(classes.size() + 1)).first->second;
        }
        addBytes(result.unaliasedBytes, bytes);
        transient.push_back(
            {n, d.spec, life.first, life.last, bytes, alignment, UINT32_MAX, d.allowAlias, reuseClass}
        );
    }
    result.aliases = TransientAllocator::plan(transient, chain);
    for (auto& group : result.aliases.groups) {
        auto spec = graph.desc(group.occupants.front()).spec;
        for (auto n : group.occupants) {
            roots[n].slot = uint32_t(result.slots.size());
            if (auto* b = std::get_if<hw::BufferDescriptor>(&spec)) {
                b->size = group.size;
                b->alignment = group.alignment;
                b->usage = b->usage | graph.desc(n).usage();
            }
        }
        result.slots.push_back({spec});
        addBytes(result.transientBytes, group.size);
    }
    for (auto& l : lives) {
        if (l.live()) {
            auto& root = roots[l.root];
            if (root.slot == invalid) {
                root.slot = uint32_t(result.slots.size());
                result.slots.push_back({graph.desc(l.root).spec, graph.nodes()[l.root].handle.id});
            }
            l.slot = root.slot;
        }
    }
    return result;
}

} // namespace heisenberg::RenderGraph
