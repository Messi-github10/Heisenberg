#include "ExportPipeline.hpp"

#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>
#include <RenderEngine/Color/ColorConfiguration.hpp>
#include <RenderEngine/RenderEngine.hpp>

#include <algorithm>
#include <stdexcept>

namespace heisenberg {
struct ExportPipeline::Video {
    renderer::RenderEngine renderer;
    renderer::color::ColorConfiguration color;
    std::unique_ptr<renderer::PlaceboConverter> converter;
};

ExportPipeline::ExportPipeline(const ExportSessionConfig& c, CompositionExecutor::Cancel stop)
    : context_{0, stop} {
    CompositionExecutor::Options options{c.output.hardwareDecode, CompositionErrorPolicy::Strict};
    options.parallel = c.output.parallelDecode;
    options.allowFallback = c.output.allowDecodeFallback;
    const auto opened = executor_.open(c.plan, options, context_);
    if (!opened) {
        throw std::runtime_error(opened.error);
    }
    for (const auto& t : c.output.targets) {
        for (const auto& audio : t.audio) {
            if (audio.bus == "main" || buses_.contains(audio.bus)) {
                continue;
            }
            auto plan = c.plan;
            const auto trackId = audio.bus.substr(6);
            std::erase_if(plan.tracks, [&](const auto& track) { return track.id != trackId; });
            auto bus = std::make_unique<CompositionExecutor>();
            auto status = bus->open(plan, options, context_);
            if (!status) {
                throw std::runtime_error(status.error);
            }
            buses_.emplace(audio.bus, std::move(bus));
        }
    }
    if (!std::ranges::any_of(c.output.targets, &ExportTarget::video)) {
        return;
    }
    video_ = std::make_unique<Video>();
    auto& renderer = video_->renderer;
    std::string error;
    if (!renderer.initialize(&error)) {
        throw std::runtime_error(error);
    }
    renderer.setCancellation(std::move(stop));
    if (c.effectGraph && !renderer.setEffectGraphSnapshot(*c.effectGraph, &error)) {
        throw std::runtime_error(error);
    }
}

ExportPipeline::~ExportPipeline() = default;

renderer::RenderedFrame ExportPipeline::videoFrame(int64_t frame) {
    if (!video_) {
        throw std::logic_error("Video branch disabled");
    }
    const auto decoded = executor_.videoFrame(frame, context_);
    if (!decoded) {
        throw std::runtime_error(decoded.error);
    }
    const auto& sample = decoded.value;
    const auto& plan = *sample.plan;
    const auto visible =
        std::ranges::count_if(plan.videoSamplesAt(frame), [](const auto& s) { return !s.hidden; });
    if (sample.layers.size() != visible) {
        throw std::runtime_error("Missing required picture at project frame " + std::to_string(frame));
    }
    if (sample.approximate || sample.degraded || sample.targetPosition != frame) {
        throw std::runtime_error("Inexact composition at frame " + std::to_string(frame));
    }
    for (const auto& layer : sample.layers) {
        if (!layer.frame) {
            throw std::runtime_error("Missing frame for " + layer.clipId);
        }
        const auto track = std::ranges::find(plan.tracks, layer.trackId, &CompositionTrack::id);
        if (track == plan.tracks.end()) {
            throw std::runtime_error("Unknown video layer track");
        }
        const auto clip = std::ranges::find(track->clips, layer.clipId, &CompositionClip::id);
        if (clip == track->clips.end()) {
            throw std::runtime_error("Unknown video clip");
        }
        const auto assignment = plan.colorSettings.inputColorSpaces.find(clip->mediaRef);
        const auto resolved = video_->color.resolveInput(
            layer.frame->spec(),
            assignment == plan.colorSettings.inputColorSpaces.end() ? "" : assignment->second,
            plan.colorSettings.inputPolicyVersion
        );
        if (resolved.source == renderer::color::InputSelectionSource::Fallback) {
            throw std::runtime_error("Resolve input color space before export: " + clip->mediaRef);
        }
    }
    renderer::RenderRequest request;
    request.plan = &plan;
    request.immutablePlan = sample.plan;
    request.targetFrame = frame;
    request.layers = sample.layers;
    request.blank = sample.blank;
    request.strict = true;
    renderer::ColorOutputRequest target;
    target.display = plan.colorSettings.exportOutput.display;
    target.view = plan.colorSettings.exportOutput.view;
    std::string error;
    auto result = video_->renderer.renderOutput(request, target, &error);
    if (!result) {
        throw std::runtime_error(error);
    }
    return result;
}

void ExportPipeline::download(const renderer::RenderedFrame& frame, AVFrame& yuv) {
    if (!video_->converter) {
        video_->converter = std::make_unique<renderer::PlaceboConverter>();
    }
    video_->converter->download(frame, yuv);
}

std::shared_ptr<const AudioFrame>
ExportPipeline::audioSamples(const std::string& bus, int64_t begin, int64_t end) {
    auto& executor = bus == "main" ? executor_ : *buses_.at(bus);
    auto pcm = executor.audioSamples(begin, end, context_);
    if (!pcm) {
        throw std::runtime_error(pcm.error);
    }
    if (!pcm.value || pcm.degraded || pcm.value->samples() != end - begin || !pcm.value->hasPosition() ||
        pcm.value->position() != begin) {
        throw std::runtime_error("Incomplete PCM at sample " + std::to_string(begin));
    }
    return pcm.value;
}
} // namespace heisenberg
