#include "DependencyGraph.hpp"

#include <atomic>

namespace heisenberg::RenderGraph {

namespace {
std::atomic<uint64_t> nextGraph{1};
}

DependencyGraph::DependencyGraph() : owner_(nextGraph++) {}

GraphResourceHandle DependencyGraph::create(GraphResourceDesc d) {
    GraphResourceHandle handle{owner_, d.type(), uint32_t(resources_.size()), 0};
    resources_.push_back(std::move(d));
    versions_.push_back({NodeId(nodes_.size())});
    nodes_.push_back({handle});
    return handle;
}

NodeId DependencyGraph::index(GraphResourceHandle h) const {
    if (h.graph != owner_ || h.id >= versions_.size() || h.version >= versions_[h.id].size() ||
        h.type != resources_[h.id].type()) {
        throw std::invalid_argument("Foreign or invalid graph resource");
    }
    return versions_[h.id][h.version];
}

PassId DependencyGraph::add(PassDescriptor d) {
    auto id = PassId(passes_.size());
    passes_.push_back({id, std::move(d)});
    return id;
}

void DependencyGraph::connect(PassId before, PassId after) {
    auto& a = passes_.at(before);
    auto& b = passes_.at(after);
    a.successors.insert(after);
    b.predecessors.insert(before);
}

GraphResourceHandle
DependencyGraph::access(PassId pass, GraphResourceHandle h, hw::Access state, Range range, hw::Usage usage) {
    auto node = index(h);
    auto& versions = versions_[h.id];
    auto& p = passes_.at(pass);
    const bool external = desc(node).source != Source::Transient;
    if (writes(state) && versions.back() != node) {
        throw std::invalid_argument(p.descriptor.name + ": write requires latest version");
    }
    if (reads(state)) {
        nodes_[node].consumers.push_back(pass);
        if (nodes_[node].producer != invalid) {
            connect(nodes_[node].producer, pass);
        }
    }
    if (writes(state)) {
        const auto previous = node;
        if (external && nodes_[previous].producer != invalid && nodes_[previous].producer != pass) {
            connect(nodes_[previous].producer, pass);
        }
        ++h.version;
        node = NodeId(nodes_.size());
        nodes_.push_back({h, previous, pass, {}, external || reads(state)});
        versions.push_back(node);
        if (external) {
            p.descriptor.sideEffect = true;
        }
    }
    p.accesses.push_back({node, state, range, usage});
    return h;
}

} // namespace heisenberg::RenderGraph
