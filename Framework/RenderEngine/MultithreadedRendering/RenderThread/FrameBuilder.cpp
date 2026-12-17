#include "FrameBuilder.hpp"
#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>

namespace heisenberg::MultithreadedRendering {

std::shared_ptr<pr::RenderTaskContext> FrameBuilder::prepare(RenderFrameContext& f, FramePlan plan,
                                                             hw::DriverApi& api, size_t workers) {
    if (plan.batches.empty()) throw std::invalid_argument("Missing frame batches");
    auto ctx = std::make_shared<pr::RenderTaskContext>();
    ctx->frame = f.id;
    ctx->snapshot = f.request.snapshot;
    ctx->resources = api.resources();
    ctx->capabilities = api.capabilities();
    ctx->resolve = std::move(plan.resolve);
    if (plan.output.texture) plan.output.hold = ctx->resources->acquire(plan.output.texture.id());
    f.output = std::move(plan.output);
    f.commands.resize(plan.batches.size());
    f.submissions.reserve(plan.batches.size());
    size_t ordinal = 0;
    for (size_t i = 0; i < plan.batches.size(); ++i) {
        auto& src = plan.batches[i];
        auto& out = f.commands[i];
        out.uploads = std::move(src.uploads);
        out.readbacks = std::move(src.readbacks);
        for (auto& pass : src.passes) {
            out.passes.push_back({pass.pass, {}});
            // Existing recorders may block on external events. Preserve their worker affinity.
            for (auto& record : pass.layers) {
                pr::LayerWork work;
                work.cost = plan.policy.targetCost > UINT32_MAX ? UINT32_MAX : uint32_t(plan.policy.targetCost);
                work.record = [fn = std::move(record)](const pr::CommandBuildContext& c) {
                    fn(c.snapshot, c.builder, c.stop);
                };
                ctx->items.push_back({ordinal, pass.pass, std::move(work), true});
            }
            for (auto& work : pass.work) ctx->items.push_back({ordinal, pass.pass, std::move(work)});
            ++ordinal;
        }
    }
    ctx->partition(workers, plan.policy);
    const auto& snapshot = *ctx->snapshot;
    if (cachedPlan_.lock() != snapshot.plan) {
        samplers_.clear();
        cachedPlan_ = snapshot.plan;
    }
    if (snapshot.plan && !snapshot.sourceMode) {
        for (size_t i = 0; i < ctx->items.size(); ++i) {
            if (auto index = ctx->items[i].work.layer) {
                const auto& layer = snapshot.layers[*index];
                auto it = samplers_.find({layer.trackId,layer.clipId});
                if (it != samplers_.end()) ctx->prepared[i].sampler = it->second;
            }
        }
    }
    return ctx;
}

void FrameBuilder::collect(RenderFrameContext& f, pr::RenderTaskContext& ctx) {
    // Ordinals distinguish repeated pass IDs and preserve empty passes across batches.
    std::vector<BuiltPass*> passes;
    for (auto& batch : f.commands)
        for (auto& pass : batch.passes) passes.push_back(&pass);
    for (auto& partition : ctx.results)
        for (auto& local : partition)
            passes.at(local.passIndex)->lists.push_back(std::move(local.commands));

    const auto& snapshot = *ctx.snapshot;
    for (auto& prepared : ctx.prepared) {
        for (auto& diagnostic : prepared.diagnostics) f.diagnostics.push_back(std::move(diagnostic));
        if (prepared.sampler && prepared.layer && cachedPlan_.lock() == snapshot.plan) {
            const auto& layer = snapshot.layers.at(*prepared.layer);
            samplers_.try_emplace({layer.trackId,layer.clipId}, prepared.sampler);
        }
    }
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
