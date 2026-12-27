#pragma once

#include "GraphCompiler.hpp"

#include <list>

namespace heisenberg::RenderGraph {

class GraphPlanCache {
  public:
    explicit GraphPlanCache(size_t limit = 32) : limit_(limit) {}

    static std::string key(const DependencyGraph&);
    GraphPlan get(const DependencyGraph&);
    void invalidate(const DependencyGraph&);

    void clear() {
        plans_.clear();
    }

    size_t size() const {
        return plans_.size();
    }

  private:
    size_t limit_;
    std::list<GraphPlan> plans_;
};

} // namespace heisenberg::RenderGraph
