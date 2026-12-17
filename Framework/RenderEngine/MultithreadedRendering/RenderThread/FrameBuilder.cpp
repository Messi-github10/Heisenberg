#include "FrameBuilder.hpp"
#include <ThreadSystem/JobSystem/JobSystem.hpp>
#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>

namespace heisenberg::MultithreadedRendering {

JobHandle FrameBuilder::build(RenderFrameContext& f, FramePlan plan, hw::DriverApi& api,
                              JobSystem& jobs, DriverThread::Post post, std::function<void(JobResult)> done) {
    if (plan.batches.empty()) throw std::invalid_argument("Missing frame batches");
    auto resources = api.resources();
    auto caps = std::make_shared<const hw::DriverCapabilities>(api.capabilities());
    if (plan.output.texture) plan.output.hold = resources->acquire(plan.output.texture.id());
    f.output = std::move(plan.output);
    f.commands.resize(plan.batches.size());
    f.submissions.reserve(plan.batches.size());
    JobSubmission work;
    work.category = f.request.source == FrameSource::Export ? JobCategory::Export :
                    f.request.source == FrameSource::Cache ? JobCategory::Background : JobCategory::Preview;
    work.post = std::move(post);
    work.onComplete = std::move(done);
    auto token = work.stopToken();
    auto snapshot = f.request.snapshot;
    for (size_t i = 0; i < plan.batches.size(); ++i) {
        auto& src = plan.batches[i];
        auto& out = f.commands[i];
        out.uploads = std::move(src.uploads);
        out.readbacks = std::move(src.readbacks);
        out.passes.reserve(src.passes.size());
        for (auto& pass : src.passes) {
            auto& built = out.passes.emplace_back();
            built.pass = pass.pass;
            built.lists.resize(pass.layers.size());
            for (size_t j = 0; j < pass.layers.size(); ++j) {
                auto* list = &built.lists[j];
                work.graph.emplace([=, record = std::move(pass.layers[j])] {
                    if (token.stop_requested()) return;
                    rc::CommandBuilder builder(*list, resources, *caps);
                    record(*snapshot, builder, token);
                    list->seal();
                });
            }
        }
    }
    return jobs.submit(std::move(work));
}

void FrameBuilder::publish(RenderFrameContext& f, FramePipeline& pipeline, DriverThread& driver,
                           const DriverThread::Post& post, const DriverThread::Progress& progress,
                           const std::function<FrameStatus()>& currentStatus) {
    auto& api = driver.api();
    if (!api.idle()) throw std::logic_error("Unpublished control commands");
    try {
        for (size_t i = 0; i < f.commands.size(); ++i) {
            // Queue backpressure may have delayed the previous publication.
            if (auto status = currentStatus(); status != FrameStatus::Succeeded) {
                pipeline.cancel(f.id, status);
                break;
            }
            auto& batch = f.commands[i];
            for (auto& upload : batch.uploads) api.upload(std::move(upload));
            for (auto& pass : batch.passes) rc::CommandExecutor::execute({api, pass.pass}, pass.lists);
            for (auto& read : batch.readbacks) api.readback(std::move(read));
            pipeline.record(driver.publish(f.id, i, i+1 == f.commands.size(), post, progress));
        }
    } catch (...) {
        // Only the current recording rolls back. Published batches remain on the frame.
        api.cancel();
        throw;
    }
}

} // namespace heisenberg::MultithreadedRendering
