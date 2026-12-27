#pragma once

#include "PassNode.hpp"
#include "ResourceNode.hpp"

namespace heisenberg::RenderGraph {

class DependencyGraph {
  public:
    DependencyGraph();
    DependencyGraph(const DependencyGraph&) = delete;
    DependencyGraph(DependencyGraph&&) noexcept = default;

    const auto& passes() const {
        return passes_;
    }

    const auto& resources() const {
        return resources_;
    }

    const auto& nodes() const {
        return nodes_;
    }

    const auto& outputs() const {
        return outputs_;
    }

    const PassNode& pass(PassId id) const {
        return passes_.at(id);
    }

    const auto& predecessors(PassId id) const {
        return pass(id).predecessors;
    }

    const auto& successors(PassId id) const {
        return pass(id).successors;
    }

    NodeId index(GraphResourceHandle) const;

    GraphResourceHandle base(uint32_t resource) const {
        return nodes_.at(versions_.at(resource).front()).handle;
    }

    const GraphResourceDesc& desc(NodeId n) const {
        return resources_.at(nodes_.at(n).handle.id);
    }

  private:
    friend class GraphBuilder;
    friend class PassBuilder;
    GraphResourceHandle create(GraphResourceDesc);
    PassId add(PassDescriptor);
    void connect(PassId before, PassId after);
    GraphResourceHandle access(PassId, GraphResourceHandle, hw::Access, Range, hw::Usage);
    uint64_t owner_;
    std::vector<GraphResourceDesc> resources_;
    std::vector<std::vector<NodeId>> versions_;
    std::vector<PassNode> passes_;
    std::vector<ResourceNode> nodes_;
    std::vector<NodeId> outputs_;
};

} // namespace heisenberg::RenderGraph
