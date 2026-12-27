#include "GraphPlanCache.hpp"

namespace heisenberg::RenderGraph {

// Length-prefix strings and encode individual fields, without object padding,
// callback addresses, frame parameters, handle owners or GPU identities.
std::string GraphPlanCache::key(const DependencyGraph& graph) {
    std::string key;
    auto put = [&](auto value) { key.append(reinterpret_cast<const char*>(&value), sizeof(value)); };
    auto text = [&](const std::string& s) {
        put(s.size());
        key.append(s);
    };
    put(graph.resources().size());
    for (const auto& d : graph.resources()) {
        text(d.name);
        put(d.type());
        put(d.source);
        put(d.initialized);
        put(d.allowAlias);
        text(d.contract.colorSpace);
        put(d.contract.alpha);
        if (auto* b = std::get_if<hw::BufferDescriptor>(&d.spec)) {
            put(b->size);
            put(b->usage);
            put(b->alignment);
            put(b->host);
            put(b->dedicated);
        } else {
            const auto& t = std::get<hw::TextureDescriptor>(d.spec);
            put(t.size.width);
            put(t.size.height);
            put(t.size.depth);
            put(t.format);
            put(t.usage);
            put(t.levels);
            put(t.dedicated);
        }
    }
    put(graph.nodes().size());
    for (const auto& n : graph.nodes()) {
        put(n.handle.id);
        put(n.handle.version);
        put(n.previous);
        put(n.producer);
        put(n.inPlace);
    }
    put(graph.passes().size());
    for (const auto& p : graph.passes()) {
        const auto& d = p.descriptor;
        text(d.name);
        put(d.type);
        put(d.sideEffect);
        text(d.program);
        put(d.parameterBytes);
        put(d.layout.size());
        for (auto b : d.layout) {
            put(b.slot);
            put(b.type);
        }
        put(p.accesses.size());
        for (auto a : p.accesses) {
            put(a.node);
            put(a.state);
            put(a.range.offset);
            put(a.range.count);
            put(a.usage);
        }
        put(p.predecessors.size());
        for (auto prev : p.predecessors) {
            put(prev);
        }
    }
    put(graph.outputs().size());
    for (auto n : graph.outputs()) {
        put(n);
    }
    return key;
}

GraphPlan GraphPlanCache::get(const DependencyGraph& graph) {
    auto signature = key(graph);
    auto found = std::ranges::find_if(plans_, [&](const auto& p) { return p->key == signature; });
    if (found != plans_.end()) {
        plans_.splice(plans_.begin(), plans_, found);
        return plans_.front();
    }
    auto plan = GraphCompiler::compile(graph);
    plans_.push_front(plan);
    if (plans_.size() > limit_) {
        plans_.pop_back();
    }
    return plan;
}

void GraphPlanCache::invalidate(const DependencyGraph& graph) {
    auto signature = key(graph);
    plans_.remove_if([&](const auto& p) { return p->key == signature; });
}

} // namespace heisenberg::RenderGraph
