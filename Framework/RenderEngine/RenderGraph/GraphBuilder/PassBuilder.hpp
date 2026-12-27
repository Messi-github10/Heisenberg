#pragma once

#include <RenderEngine/RenderGraph/DependencyGraph/DependencyGraph.hpp>

namespace heisenberg::RenderGraph {

class GraphBuilder;

class PassBuilder {
  public:
    PassId id() const {
        return id_;
    }

    void
    read(GraphResourceHandle, hw::Access state = hw::Access::ComputeRead, Range = {}, hw::Usage usage = {});
    GraphResourceHandle write(GraphResourceHandle, hw::Access state = hw::Access::ComputeWrite, Range = {});
    GraphResourceHandle readWrite(GraphResourceHandle, Range = {});
    void after(PassId);
    void record(Record);

  private:
    friend class GraphBuilder;

    PassBuilder(GraphBuilder& graph, PassId id) : graph_(graph), id_(id) {}

    GraphBuilder& graph_;
    PassId id_;
};

} // namespace heisenberg::RenderGraph
