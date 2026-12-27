#include "GraphPlanCache.hpp"

#include <RenderEngine/RenderGraph/BarrierPlanner/BarrierPlanner.hpp>

#include <queue>

namespace heisenberg::RenderGraph {

GraphError::GraphError(PassId p, NodeId n, std::string message)
    : std::invalid_argument(
          (p == invalid ? "" : "Pass " + std::to_string(p) + " ") +
          (n == invalid ? "" : "resource node " + std::to_string(n) + " ") + message
      ),
      pass(p), resource(n) {}

namespace {
void validateAccess(PassNode& p, ResourceAccess& a, const GraphResourceDesc& d) {
    auto fail = [&](std::string message) {
        throw GraphError(p.id, a.node, p.descriptor.name + " / " + d.name + ": " + message);
    };
    try {
        a.range = a.range.normalized(d.length());
    } catch (const std::out_of_range& e) {
        fail(e.what());
    }
    using enum hw::Usage;
    using enum hw::Access;
    const bool copy = a.state == TransferRead || a.state == TransferWrite;
    if (copy != (p.descriptor.type == PassType::Copy)) {
        fail("Pass type and access stage disagree");
    }
    auto usage = Storage;
    if (copy) {
        usage = a.state == TransferRead ? CopySrc : CopyDst;
    } else if (a.state == ComputeRead) {
        auto other = d.type() == ResourceType::Image ? Sampled : Uniform;
        if (a.usage == other || (a.usage == hw::Usage{} && !hw::has(d.usage(), Storage))) {
            usage = other;
        }
    } else if (!writes(a.state)) {
        fail("Invalid access state");
    }
    if ((a.usage != hw::Usage{} && a.usage != usage) || !hw::has(d.usage(), usage)) {
        fail("Incompatible resource usage");
    }
    a.usage = usage;
}

std::vector<PassId> sort(const std::vector<PassNode>& passes, const std::vector<bool>& keep) {
    std::priority_queue<PassId, std::vector<PassId>, std::greater<>> ready;
    std::vector<size_t> degree(passes.size());
    for (const auto& p : passes) {
        if (keep[p.id]) {
            for (auto prev : p.predecessors) {
                if (keep[prev]) {
                    ++degree[p.id];
                }
            }
            if (!degree[p.id]) {
                ready.push(p.id);
            }
        }
    }
    std::vector<PassId> order;
    while (!ready.empty()) {
        auto id = ready.top();
        ready.pop();
        order.push_back(id);
        for (auto next : passes[id].successors) {
            if (keep[next] && !--degree[next]) {
                ready.push(next);
            }
        }
    }
    for (auto& p : passes) {
        if (degree[p.id]) {
            throw GraphError(p.id, invalid, p.descriptor.name + ": cyclic dependency");
        }
    }
    return order;
}

// A fresh transient write defines only the written interval. In-place updates
// preserve other initialized intervals from the previous version.
bool defined(NodeId n, Range r, const DependencyGraph& graph, const std::vector<Range>& written) {
    std::vector<Range> spans;
    while (n != invalid) {
        auto& node = graph.nodes()[n];
        if (node.producer == invalid) {
            if (graph.desc(n).initialized) {
                return true;
            }
            break;
        }
        if (written[n].contains(r)) {
            return true;
        }
        spans.push_back(written[n]);
        n = node.inPlace ? node.previous : invalid;
    }
    std::ranges::sort(spans, {}, &Range::offset);
    auto begin = r.offset;
    for (auto span : spans) {
        if (span.offset > begin) {
            break;
        }
        begin = std::max(begin, span.end());
    }
    return begin >= r.end();
}
} // namespace

GraphPlan GraphCompiler::compile(const DependencyGraph& graph) {
    auto passes = graph.passes();
    const auto& nodes = graph.nodes();
    std::vector<Range> written(nodes.size());
    std::vector<NodeId> roots(nodes.size());
    for (NodeId i = 0; i < nodes.size(); ++i) {
        const auto& d = graph.desc(i);
        roots[i] = nodes[i].inPlace ? roots[nodes[i].previous] : i;
        if (nodes[i].previous != invalid) {
            continue;
        }
        try {
            if (auto* b = std::get_if<hw::BufferDescriptor>(&d.spec)) {
                gpu::BufferPool::bytes(*b);
                if (d.contract != ImageContract{}) {
                    throw std::invalid_argument("Image contract on buffer");
                }
            } else {
                gpu::TexturePool::bytes(std::get<hw::TextureDescriptor>(d.spec));
            }
        } catch (const std::exception& e) {
            throw GraphError(invalid, i, d.name + ": " + e.what());
        }
    }
    for (auto& p : passes) {
        const auto& d = p.descriptor;
        std::set<uint32_t> slots;
        if (d.parameterBytes % 4 || (d.type == PassType::Copy && (!d.layout.empty() || d.parameterBytes))) {
            throw GraphError(p.id, invalid, d.name + ": invalid parameter layout");
        }
        for (auto b : d.layout) {
            if (!slots.insert(b.slot).second) {
                throw GraphError(p.id, invalid, d.name + ": duplicate binding slot");
            }
        }
        for (auto& a : p.accesses) {
            validateAccess(p, a, graph.desc(a.node));
            if (writes(a.state)) {
                written[a.node] = a.range;
            }
            for (const auto& b : p.accesses) {
                if (&b == &a) {
                    break;
                }
                if (roots[a.node] == roots[b.node] && a.range.overlaps(b.range) &&
                    (writes(a.state) || writes(b.state))) {
                    throw GraphError(
                        p.id, a.node, d.name + ": overlapping accesses require a single readWrite"
                    );
                }
            }
        }
    }
    for (auto& p : passes) {
        for (auto& a : p.accesses) {
            if (reads(a.state)) {
                auto src = writes(a.state) ? nodes[a.node].previous : a.node;
                if (!defined(src, a.range, graph, written)) {
                    throw GraphError(
                        p.id, src, p.descriptor.name + ": undefined read of " + graph.desc(src).name
                    );
                }
            }
        }
    }

    std::vector<bool> keep(passes.size(), true);
    sort(passes, keep); // Reject cycles even in branches not requested this frame.
    keep.assign(passes.size(), false);
    std::vector<PassId> pending;
    for (auto n : graph.outputs()) {
        if (!defined(n, {0, graph.desc(n).length()}, graph, written)) {
            throw GraphError(invalid, n, "Undefined output " + graph.desc(n).name);
        }
        if (nodes[n].producer != invalid) {
            pending.push_back(nodes[n].producer);
        }
    }
    for (auto& p : passes) {
        if (p.descriptor.sideEffect) {
            pending.push_back(p.id);
        }
    }
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        if (keep[id]) {
            continue;
        }
        keep[id] = true;
        for (auto prev : passes[id].predecessors) {
            pending.push_back(prev);
        }
    }
    // Only surviving readers constrain destructive writes. These ordering edges
    // must never resurrect an otherwise unused diagnostic branch.
    for (NodeId i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (!node.inPlace || !keep[node.producer]) {
            continue;
        }
        for (NodeId old = node.previous; old != invalid && roots[old] == roots[i];
             old = nodes[old].previous) {
            if (std::ranges::find(graph.outputs(), old) != graph.outputs().end()) {
                throw GraphError(node.producer, old, "In-place write would overwrite a requested output");
            }
            for (auto user : nodes[old].consumers) {
                if (!keep[user] || user == node.producer) {
                    continue;
                }
                for (auto& access : passes[user].accesses) {
                    auto src = writes(access.state) ? nodes[access.node].previous : access.node;
                    if (src == old && reads(access.state) && access.range.overlaps(written[i])) {
                        passes[user].successors.insert(node.producer);
                        passes[node.producer].predecessors.insert(user);
                    }
                }
            }
        }
    }

    auto plan = std::make_shared<CompiledRenderGraph>();
    plan->key = GraphPlanCache::key(graph);
    plan->resources = graph.resources();
    plan->outputs = graph.outputs();
    for (auto id : sort(passes, keep)) {
        auto& pass = passes[id];
        std::erase_if(pass.predecessors, [&](auto other) { return !keep[other]; });
        std::erase_if(pass.successors, [&](auto other) { return !keep[other]; });
        plan->order.push_back(std::move(pass));
    }
    plan->allocation = ResourceLifetimeAnalysis::analyze(graph, plan->order);
    plan->barriers = BarrierPlanner::plan(plan->order, plan->allocation);
    return plan;
}

} // namespace heisenberg::RenderGraph
