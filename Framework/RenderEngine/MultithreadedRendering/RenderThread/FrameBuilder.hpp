#pragma once
#include "../FramePipeline/FramePipeline.hpp"
#include "../DriverThread/DriverThread.hpp"
#include <RenderEngine/RenderCommandSystem/CommandBuilder/CommandBuilder.hpp>

namespace heisenberg::MultithreadedRendering {

using BuildList = std::function<void(const RenderSnapshot&, rc::CommandBuilder&, std::stop_token)>;
struct PassPlan {
    uint64_t pass;
    std::vector<BuildList> layers;
};
struct BatchPlan {
    std::vector<hw::Upload> uploads;
    std::vector<PassPlan> passes;
    std::vector<hw::Readback> readbacks;
};
struct FramePlan {
    std::vector<BatchPlan> batches;
    FrameOutput output;
};

// Plan order is supplied by the caller. Jobs write to fixed, disjoint positions.
using Planner = std::function<FramePlan(const RenderSnapshot&, FrameId)>;

class FrameBuilder {
public:
    static JobHandle build(RenderFrameContext&, FramePlan, hw::DriverApi&, JobSystem&,
                           DriverThread::Post, std::function<void(JobResult)>);
    static void publish(RenderFrameContext&, FramePipeline&, DriverThread&,
                        const DriverThread::Post&, const DriverThread::Progress&,
                        const std::function<FrameStatus()>& currentStatus);
};

} // namespace heisenberg::MultithreadedRendering
