#include "RenderSnapshotBuilder.hpp"

#include <cmath>

namespace heisenberg::MultithreadedRendering {

SnapshotResult
RenderSnapshotBuilder::build(const renderer::RenderRequest& r, uint64_t id, uint64_t generation) {
    SnapshotResult result;
    auto& errors = result.diagnostics;
    if ((r.previewDivisor!=1 && r.previewDivisor!=2 && r.previewDivisor!=4) ||
        (r.requireResolvedInput && r.previewDivisor!=1)) errors.emplace_back("Invalid preview resolution");
    if (r.targetFrame < 0) {
        errors.emplace_back("Negative target frame");
    }
    if (r.immutablePlan && r.plan && r.immutablePlan.get() != r.plan) {
        errors.emplace_back("Conflicting composition plans");
    }
    auto plan = r.immutablePlan;
    if (!plan && r.plan) {
        plan = std::make_shared<const CompositionPlan>(*r.plan);
    }
    const auto& settings = plan ? plan->settings : r.settings;
    std::string error;
    if (!settings.valid(&error)) {
        errors.push_back(error);
    }
    if (r.source && !*r.source) {
        errors.emplace_back("Empty source frame");
    }
    if (!r.blank && !r.source && r.layers.empty()) {
        errors.emplace_back("Missing frame content");
    }
    if (!r.blank && r.sourceMode && !r.source) {
        errors.emplace_back("Missing source-mode frame");
    }

    std::vector<SnapshotLayer> layers;
    for (const auto& layer : r.layers) {
        if (!layer.frame || !*layer.frame) {
            errors.push_back("Missing layer frame " + layer.clipId);
        }
        if (!std::isfinite(layer.opacity) || layer.opacity < 0 || layer.opacity > 1) {
            errors.push_back("Invalid opacity for layer " + layer.clipId);
        }
        if (!(layer.nextWeight>=0 && layer.nextWeight<1) ||
            (layer.nextWeight>0 && (!layer.nextFrame || !*layer.nextFrame || !layer.frame ||
             layer.nextFrame->spec().width != layer.frame->spec().width ||
             layer.nextFrame->spec().height != layer.frame->spec().height))) {
            errors.push_back("Invalid temporal interpolation for " + layer.clipId);
        }
        layers.push_back(
            {layer.frame, layer.trackId, layer.clipId, layer.clipLocalFrame, layer.opacity, layer.temporal, layer.nextFrame, layer.nextWeight}
        );
    }
    if (errors.empty()) {
        result.snapshot = std::make_shared<const RenderSnapshot>(RenderSnapshot{
            id, generation, r.targetFrame, r.clipLocalFrame, plan, r.source, std::move(layers), settings,
            r.clipId, r.inputColorSpace, r.sourceId, r.sourceMode, r.blank, r.strict, r.previewDivisor
        });
    }
    return result;
}

} // namespace heisenberg::MultithreadedRendering
