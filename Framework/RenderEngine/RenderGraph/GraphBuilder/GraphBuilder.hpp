#pragma once

#include "PassBuilder.hpp"

namespace heisenberg::RenderGraph {

class GraphBuilder {
  public:
    PassBuilder addPass(PassDescriptor, Record = {});
    GraphResourceHandle create(std::string name, ResourceSpec, ImageContract = {}, bool allowAlias = true);
    GraphResourceHandle import(std::string name, ResourceSpec, ImageContract = {}, bool initialized = true);
    GraphResourceHandle
    persistent(std::string name, ResourceSpec, ImageContract = {}, bool initialized = true);
    void output(GraphResourceHandle);
    // Bind the only written version directly to caller-owned storage.
    GraphResourceHandle externalOutput(GraphResourceHandle);

    const DependencyGraph& graph() const {
        return graph_;
    }

    const Record& recorder(PassId id) const {
        return recorders_.at(id);
    }

  private:
    friend class PassBuilder;
    DependencyGraph graph_;
    std::vector<Record> recorders_;
};

} // namespace heisenberg::RenderGraph
