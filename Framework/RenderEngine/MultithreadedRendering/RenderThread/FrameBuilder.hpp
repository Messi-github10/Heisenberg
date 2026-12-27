#pragma once

#include <RenderEngine/MultithreadedRendering/FramePipeline/FramePipeline.hpp>
#include <RenderEngine/MultithreadedRendering/DriverThread/DriverThread.hpp>
#include <RenderEngine/ParallelRendering/RenderTaskGraph/RenderTaskGraph.hpp>

#include <map>

#include <RenderEngine/RenderGraph/GraphExecutor/GraphExecutor.hpp>

namespace heisenberg::MultithreadedRendering {

namespace pr = heisenberg::ParallelRendering;
namespace rg = heisenberg::RenderGraph;
using BuildList = std::function<void(const RenderSnapshot&, rc::CommandBuilder&, std::stop_token)>;

struct PassPlan {
    uint64_t pass;
    std::vector<BuildList> layers;
    std::vector<pr::LayerWork> work;
};

struct BatchPlan {
    std::vector<hw::Upload> uploads;
    std::vector<PassPlan> passes;
    std::vector<hw::Readback> readbacks;
};

struct FramePlan {
    std::vector<BatchPlan> batches;
    FrameOutput output;
    pr::PartitionPolicy policy;
    pr::ResolveBindings resolve;
    std::optional<rg::GraphRequest> graph;
    RenderFrameContext::GraphFactory planGraph;
    std::vector<pr::LayerWork> preparation;
};

// Plan order is supplied by the caller. Jobs write to fixed, disjoint positions.
using Planner = std::function<FramePlan(const RenderSnapshot&, FrameId)>;

class FrameBuilder {
  public:
    std::shared_ptr<pr::RenderTaskContext>
    prepare(RenderFrameContext&, FramePlan, hw::DriverApi&, size_t workers);
    void collect(RenderFrameContext&, pr::RenderTaskContext&);
    static void publish(
        RenderFrameContext&,
        FramePipeline&,
        DriverThread&,
        const DriverThread::Post&,
        const DriverThread::Progress&,
        const std::function<FrameStatus()>& currentStatus
    );
    void finish(RenderFrameContext&);

  private:
    std::unique_ptr<rg::GraphExecutor> graphExecutor_;
    std::weak_ptr<const CompositionPlan> cachedPlan_;
    std::map<std::pair<std::string, std::string>, std::shared_ptr<const PreparedClipAppearance>> samplers_;
};

} // namespace heisenberg::MultithreadedRendering
