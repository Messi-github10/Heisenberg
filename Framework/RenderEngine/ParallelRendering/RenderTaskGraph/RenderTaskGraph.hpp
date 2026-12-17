#pragma once
#include "RenderTaskContext.hpp"
#include <ThreadSystem/JobSystem/JobHandle.hpp>
#include <ThreadSystem/JobSystem/JobSystemConfig.hpp>

namespace heisenberg { class JobSystem; }

namespace heisenberg::ParallelRendering {

using Post = std::function<void(std::function<void()>)>;
using Completion = std::function<void(JobResult)>;

struct RenderTaskGraph {
    static void runInline(RenderTaskContext&, Stage);
    static JobHandle submit(JobSystem&, std::shared_ptr<RenderTaskContext>, Stage,
                            JobCategory, Post, Completion);
};

} // namespace heisenberg::ParallelRendering
