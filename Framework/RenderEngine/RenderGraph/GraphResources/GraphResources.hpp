#pragma once

#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#include <RenderEngine/RenderGraph/GraphCompiler/CompiledRenderGraph.hpp>
#include <RenderEngine/RenderGraph/GraphBuilder/GraphBuilder.hpp>
#include <Resources/Pool/ResourcePool.hpp>

#include <map>

namespace heisenberg::RenderGraph {

using PhysicalResource = std::variant<hw::Buffer, hw::Texture>;
using ResourceHold = gpu::ResourcePointer<const hw::ResourceInfo>;
using PoolLoan = std::variant<gpu::Loan<hw::Buffer>, gpu::Loan<hw::Texture>>;

struct ExternalBinding {
    PhysicalResource resource;
    ImageContract contract;
    BoundaryState state;
    // Return ownership with a completion point, without blocking the render thread.
    std::function<void(hw::Completion, std::optional<hw::Access>)> release;
};

struct GraphOutput {
    GraphResourceHandle handle;
    PhysicalResource resource;
    ImageContract contract;
    hw::Access state;
    hw::Completion ready;
    ResourceHold hold;
};

using ExternalBindings = std::map<GraphResourceHandle, ExternalBinding>;

class GraphResources {
  public:
    GraphResources(std::shared_ptr<const GraphBuilder>, GraphPlan, ExternalBindings);
    const PhysicalResource& physical(GraphResourceHandle) const;
    const GraphResourceDesc& desc(GraphResourceHandle) const;

    const GraphBuilder& builder() const {
        return *builder_;
    }

    const CompiledRenderGraph& plan() const {
        return *plan_;
    }

    const std::vector<BarrierStep>& barriers() const {
        return barriers_;
    }

    hw::Barrier barrier(const Transition&) const;
    hw::View view(NodeId, Range) const;

  private:
    friend class GraphExecutor;
    friend class OfflineRecordingFixture;
    void bind(hw::DriverApi&, gpu::ResourcePool&, bool singleBatch);
    void giveBack(hw::DriverApi&, gpu::ResourcePool&, const hw::Completion&);
    std::vector<GraphOutput> outputs(const hw::Completion&) const;

    struct Slot {
        PhysicalResource resource;
        std::optional<PoolLoan> loan;
        BoundaryState state;
        ResourceHold hold;
    };

    std::shared_ptr<const GraphBuilder> builder_;
    GraphPlan plan_;
    ExternalBindings inputs_;
    std::vector<Slot> slots_;
    std::vector<ResourceHold> pipelines_;
    std::map<std::pair<NodeId, Range>, hw::View> views_;
    std::vector<BarrierStep> barriers_;
    hw::Completion setup_;
};

} // namespace heisenberg::RenderGraph
