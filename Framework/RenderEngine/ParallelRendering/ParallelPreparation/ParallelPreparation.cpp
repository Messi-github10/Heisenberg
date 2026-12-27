#include "ParallelPreparation.hpp"

#include <stdexcept>

namespace heisenberg::ParallelRendering {

namespace {
hw::Format workingFormat(WorkingFormat format) {
    switch (format) {
    case WorkingFormat::Rgba8:
        return hw::Format::RGBA8;
    case WorkingFormat::Rgba32f:
        return hw::Format::RGBA32F;
    default:
        return hw::Format::RGBA16F;
    }
}

const Clip& findClip(const CompositionPlan& plan, const mt::SnapshotLayer& layer) {
    for (const auto& track : plan.tracks) {
        if (track.id != layer.trackId) {
            continue;
        }
        for (const auto& clip : track.clips) {
            if (clip.id == layer.clipId) {
                return clip.visualSnapshot;
            }
        }
    }
    throw std::invalid_argument("Layer not found in composition plan: " + layer.clipId);
}

void sample(const mt::RenderSnapshot& snapshot, const mt::SnapshotLayer& layer, PreparedLayer& out) {
    if (!layer.frame || !*layer.frame) {
        throw std::invalid_argument("Missing layer frame");
    }
    const auto& spec = layer.frame->spec();
    if (spec.width <= 0 || spec.height <= 0) {
        throw std::invalid_argument("Invalid layer frame dimensions");
    }
    out.input = {uint32_t(spec.width), uint32_t(spec.height), 1};
    out.appearance.opacity = layer.opacity;
    if (snapshot.plan && !snapshot.sourceMode) {
        const auto& clip = findClip(*snapshot.plan, layer);
        auto mode = parseBlendMode(clip.blendMode);
        if (!mode) {
            throw std::invalid_argument("Unknown blend mode for " + layer.clipId);
        }
        out.blendMode = *mode;
        out.edgeRounding = clip.edgeRounding;
        out.edgeSoftness = clip.edgeSoftness;
        std::string error;
        if (!out.sampler) {
            auto sampler = std::make_shared<PreparedClipAppearance>();
            if (!prepareClipAppearance(clip, *sampler, &error)) {
                throw std::invalid_argument(layer.clipId + ": " + error);
            }
            out.sampler = std::move(sampler);
        }
        if (!out.sampler->sample(layer.clipLocalFrame, out.appearance, &error)) {
            throw std::invalid_argument(layer.clipId + ": " + error);
        }
        if (!clip.opacityTrack) {
            out.appearance.opacity = layer.opacity;
        }
        const auto& t = out.appearance.transform;
        if (t.rotationX != 0 || t.rotationY != 0) {
            if (snapshot.strict) {
                throw std::invalid_argument("Unsupported 3D clip rotation");
            }
            out.diagnostics.push_back("Ignoring 3D rotation for " + layer.clipId);
        }
    }
    out.geometry = layerGeometry(
        out.appearance.transform, out.output.width, out.output.height, spec.width, spec.height,
        spec.sampleAspect.toDouble()
    );
}
} // namespace

void ParallelPreparation::prepare(RenderTaskContext& ctx, const WorkPartition& part) {
    const auto& snapshot = *ctx.snapshot;
    const auto& settings = snapshot.settings;
    hw::Extent canvas{uint32_t(settings.width()), uint32_t(settings.height()), 1};
    if (snapshot.sourceMode && snapshot.source) {
        auto& spec = snapshot.source->spec();
        if (spec.width <= 0 || spec.height <= 0) {
            throw std::invalid_argument("Invalid source size");
        }
        canvas = {uint32_t(spec.width), uint32_t(spec.height), 1};
    }
    for (size_t i = part.begin; i < part.end && !ctx.stop.stop_requested(); ++i) {
        const auto& item = ctx.items.at(i);
        auto& out = ctx.prepared.at(i);
        out.order = i;
        out.pass = item.pass;
        out.layer = item.work.layer;
        out.input = out.output = canvas;
        if (out.layer) {
            sample(snapshot, snapshot.layers.at(*out.layer), out);
        }
        if (item.work.evaluate) {
            item.work.evaluate(snapshot, out, ctx.stop);
        }
        if (ctx.stop.stop_requested()) {
            return;
        }
        out.requirements = PassRequirements::extract(
            item.work.operation, out.input, out.output, workingFormat(settings.workingFormat()),
            out.parameters.size()
        );
    }
}

} // namespace heisenberg::ParallelRendering
