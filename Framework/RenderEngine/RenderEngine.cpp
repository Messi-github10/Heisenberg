#include <Resources/ResourceBusy.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>
#include <RenderEngine/Interop/FrameAccess.hpp>
#include <RenderEngine/Interop/TextureTransferRegistry.hpp>
#include <Media/Frame/PooledFrame.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>

#include <Utiles/Performance/IPerformance.hpp>

#include "RenderEngine.hpp"
#include "Backend/RenderBackendAccess.hpp"

#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/Vulkan/ReadbackMemory.hpp>

#include "ColorManagement/Core/ColorPipeline.hpp"
#include "ColorManagement/Output/OutputTransform.hpp"
#include "ColorManagement/Input/InputTransform.hpp"
#include "Backend/LibPlacebo/PlaceboColorSpace.hpp"

#include <Composition/EffectGraph/EffectGraph.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImageResource.hpp>

#include "Backend/LibPlacebo/PlaceboRenderer.hpp"

#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>

#include "FrameGraph.hpp"

#include <Composition/EffectGraph/EffectManifest.hpp>

#include "MultithreadedRendering/RenderSnapshot/RenderSnapshotBuilder.hpp"
#include "RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp"
#include "ImageOperatorSystem/Operators/Blend/LayerComposite.hpp"

#include <Models/BlendMode.hpp>
#include <Composition/CompositionPlan.hpp>
#include <Composition/Grade/GradeCompiler.hpp>
#include <Composition/Grade/GradeGpuPrograms.hpp>
#include <Models/ClipAppearance.hpp>
#include <Models/LayerGeometry.hpp>
#include <RenderEngine/TextureInput.hpp>
#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

#include <Utiles/Logger/Logger.hpp>
#include <volk.h>

extern "C" {
#include <libavutil/pixdesc.h>
#include <libavutil/hwcontext.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace heisenberg::renderer {
namespace {
using namespace effects;
using namespace heisenberg::vulkan;
constexpr VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

float halfToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 31, mantissa = h & 1023, bits;
    if (exp == 0) {
        if (mantissa == 0) {
            bits = sign;
        } else {
            int e = -14;
            while (!(mantissa & 1024)) {
                mantissa <<= 1;
                --e;
            }
            bits = sign | static_cast<uint32_t>(e + 127) << 23 | (mantissa & 1023) << 13;
        }
    } else if (exp == 31) {
        bits = sign | 0x7f800000u | mantissa << 13;
    } else {
        bits = sign | (exp + 112) << 23 | mantissa << 13;
    }
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

} // namespace

struct RenderEngine::Impl {
    uint64_t sequence = 0;

    // Declared first so all dependent resources die before the imported context.
    resource::DeviceLease renderLease;
    std::shared_ptr<PlaceboGpuContext> contextLease;
    pl_gpu gpu = nullptr;
    VulkanImageContext context;
    std::unique_ptr<PlaceboRenderer> placeboRenderer;
    std::unique_ptr<color::ColorTransformPipeline> colorPipeline;
    std::unique_ptr<TextureInput> textures;
    std::unique_ptr<RenderSession> session;
    EffectGraph graphDocument;
    EffectRuntime runtime;
    std::map<std::pair<uint64_t, uint32_t>, RenderedFrame> auxiliary;

    std::shared_ptr<const CompositionPlan> appearancePlan;
    std::map<const CompositionClip*, PreparedClipAppearance> appearanceTracks;
    std::thread::id owner;
    std::function<bool()> cancelled;
    bool cancellationObserved = false;
    std::vector<std::string> reportedColorPaths;

    ~Impl() {
        if (!gpu) {
            return;
        }
        check();
        pl_gpu_finish(gpu);
        synchronizedQueueWaitIdle(context.queue);
    }

    Image appendOutput(
        FrameGraph& graph,
        Image source,
        const ColorOutputRequest& request,
        bool finishedRec709,
        ColorOutputRequest& resolved,
        color::TransformPlan& plan
    ) {
        auto processor = colorPipeline->outputProcessor(request, finishedRec709, resolved, plan);
        return graph.color(
            source, *processor.gpuProgramSnapshot(),
            {resolved.colorSpace.empty() ? resolved.display : resolved.colorSpace, rg::AlphaMode::Straight}
        );
    }

    void reportColorPath(const std::string& input, const ColorOutputRequest& output) {
        if (input.empty()) {
            return; // blank frames have no source interpretation
        }
        const auto path =
            input + " outputDisplay='" + output.display + "' outputView='" + output.view +
            (output.video.enabled
                 ? "' OCIO AP1 -> linear BT.2020 full RGB (nit/203); libplacebo maps once at target"
                 : "' OCIO display/space") +
            " outputColorSpace='" + output.colorSpace + "' presentationIntent=" +
            (output.intent == ColorOutputIntent::CodePreserving ? "SDR video code-preserving preview"
                                                                : "colorimetric");
        const auto found = std::find(reportedColorPaths.begin(), reportedColorPaths.end(), path);
        if (found != reportedColorPaths.end()) {
            std::rotate(found, found + 1, reportedColorPaths.end());
            return;
        }
        if (reportedColorPaths.size() == 64) {
            reportedColorPaths.erase(reportedColorPaths.begin());
        }
        reportedColorPaths.push_back(path);
        LOG_INFO("RenderEngine color path: {}", path);
    }

    void observeCancellation() {
        if (cancelled && cancelled()) {
            cancellationObserved = true;
        }
    }

    void checkCancellation() {
        require(!renderLease.key().generation || bool(renderLease), "Vulkan device lost");
        observeCancellation();
        require(!cancellationObserved, "Rendering cancelled");
    }

    void check() const {
        require(gpu && owner == std::this_thread::get_id(), "RenderEngine requires its initializing worker");
    }

    RenderedFrame
    allocate(VkExtent2D extent, GraphImageContract contract, int64_t position, AVRational timeBase) {
        return FrameAccess::create(context, extent, imageUsage, contract, position, timeBase);
    }
};

RenderEngine::RenderEngine() : impl_(std::make_unique<Impl>()) {}

RenderEngine::~RenderEngine() = default;

resource::DeviceKey RenderEngine::deviceKey() const {
    return impl_->renderLease.key();
}

bool RenderEngine::initialize(std::string* error) {
    try {
        auto lease = resource::applicationResources().videoDevice(resource::Api::Vulkan);
        if (!lease) {
            throw std::runtime_error("Vulkan acquisition failed: " + lease.detail);
        }
        auto context = resource::borrowPlaceboGpu(lease.value);
        if (!RenderBackendAccess::initialize(
                *this, context->plGpu(), context->plVulkan(), nullptr, nullptr, error
            )) {
            return false;
        }
        impl_->renderLease = std::move(lease.value);
        impl_->contextLease = std::move(context);
        return true;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return false;
    }
}

bool RenderBackendAccess::initialize(
    RenderEngine& engine,
    pl_gpu gpu,
    pl_vulkan vk,
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    std::string* error
) {
    auto& impl_ = engine.impl_;
    if (impl_->gpu) {
        if (error) {
            *error = "RenderEngine is already initialized";
        }
        return false;
    }
    try {
        require(gpu && vk, "RenderEngine needs an external GPU context");
        auto nativeContext = VulkanContext::shared();
        auto& shared = *nativeContext;
        require(
            vk->device == VkDevice(shared.device()) &&
                vk->queue_graphics.index == shared.graphicsQueueFamily(),
            "RenderEngine needs the shared device and graphics queue for image sharing"
        );
        impl_->gpu = gpu;
        impl_->owner = std::this_thread::get_id();
        impl_->context.instance = vk->instance;
        impl_->context.device = vk->device;
        impl_->context.physicalDevice = vk->phys_device;
        impl_->context.queueFamilyIndex = vk->queue_graphics.index;
        vkGetDeviceQueue(vk->device, vk->queue_graphics.index, 0, &impl_->context.queue);
        impl_->placeboRenderer = std::make_unique<PlaceboRenderer>(gpu);
        impl_->textures =
            std::make_unique<TextureInput>(gpu, *impl_->placeboRenderer, impl_->context, device, context);
        impl_->colorPipeline = std::make_unique<color::ColorTransformPipeline>();
        impl_->session = std::make_unique<RenderSession>();
        return true;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        engine.shutdown();
        return false;
    }
}

void RenderEngine::prepareColorWheels(const std::function<void(std::function<void()>)>& postToRenderThread) {
    impl_->check();
    // All three wheels share one shader and a pair of color conversions.
    const auto space = grade::kColorGradeAuxiliarySpace;
    impl_->session->prepareColorProgram(
        impl_->colorPipeline->processor(color::kWorkingSpace, space).gpuProgramSnapshot(), postToRenderThread
    );
    impl_->session->prepareColorProgram(
        std::make_shared<const effects::GpuProgram>(
            grade::makeColorGradeGpuProgram({}, grade::ColorGradeProgramDomain::Auxiliary)
        ),
        postToRenderThread
    );
    impl_->session->prepareColorProgram(
        impl_->colorPipeline->processor(space, color::kWorkingSpace).gpuProgramSnapshot(), postToRenderThread
    );
}

void RenderEngine::setCancellation(std::function<bool()> cancelled) {
    impl_->check();
    impl_->cancelled = std::move(cancelled);
    impl_->cancellationObserved = false;
}

void RenderEngine::shutdown() {
    if (!impl_->gpu) {
        return;
    }
    impl_->check();
    impl_ = std::make_unique<Impl>();
}

RenderedFrame RenderEngine::render(
    const CompositionPlan& plan,
    int64_t frame,
    const std::vector<CompositionVideoLayer>& layers,
    std::string* error
) {
    RenderRequest request;
    request.plan = &plan;
    request.layers = layers;
    request.settings = plan.settings;
    request.targetFrame = frame;
    request.strict = true;
    return render(request, error);
}

RenderedFrame RenderEngine::render(
    const CompositionPlan& plan,
    int64_t frame,
    const std::shared_ptr<VideoFrame>& source,
    std::string* error
) {
    std::vector<CompositionVideoLayer> layers;
    const auto samples = plan.videoSamplesAt(frame);
    if (source && !samples.empty()) {
        const auto& sample = samples.front();
        const auto& track = plan.tracks[sample.trackIndex];
        const auto& clip = track.clips[sample.clipIndex];
        layers.push_back({source, track.id, clip.id, sample.clipLocalFrame, clip.visualSnapshot.opacity});
    }
    return render(plan, frame, layers, error);
}

std::shared_ptr<AVFrame> RenderBackendAccess::readUnpacked(RenderEngine& engine, const VideoFrame& source) {
    auto& impl = *engine.impl_;
    impl.check();
    require(bool(source), "Unpack requires a source frame");
    impl.textures->beginFrame();
    auto input = impl.textures->toVulkan(source.get(), impl.renderLease, 0, {1, 24});
    FrameGraph graph(*impl.session);
    auto rgb = graph.input(std::move(input.image), {"Source RGB", rg::AlphaMode::Straight});
    auto desc = graph.outputSpec(rgb).texture;
    auto contract = kWorkingImageContract;
    contract.primaries = effects::ColorPrimaries::unknown;
    contract.transfer = effects::ColorTransfer::unknown;
    auto frame = impl.allocate({desc.size.width, desc.size.height}, contract, 0, {1, 24});
    graph.renderTo(rgb, rhi::borrowDestination(FrameAccess::image(frame), desc));
    FrameAccess::complete(frame);
    impl.textures->finishFrame();
    std::string error;
    auto pixels = engine.download(frame, DownloadFormat::RgbaFloat, &error);
    if (!pixels) {
        throw std::runtime_error(error);
    }
    pixels->color_trc = source.spec().colorTransfer;
    pixels->color_primaries = source.spec().colorPrimaries;
    return pixels;
}

RenderedFrame RenderEngine::render(const RenderRequest& request, std::string* error) {
    return renderFrame(request, nullptr, error);
}

RenderedFrame RenderEngine::renderOutput(
    const RenderRequest& request,
    const ColorOutputRequest& output,
    std::string* error
) {
    return renderFrame(request, &output, error);
}

RenderedFrame RenderEngine::renderFrame(
    const RenderRequest& submitted,
    const ColorOutputRequest* output,
    std::string* error
) {
    try {
        impl_->check();
        impl_->checkCancellation();
        if (error) {
            error->clear();
        }
        if (submitted.preview) {
            submitted.preview->resourceBusy = false;
        }
        auto normalized = submitted;
        // The public renderer saturates finite opacity. Snapshots themselves
        // always contain normalized values and reject NaN/Inf.
        for (auto& layer : normalized.layers) {
            if (std::isfinite(layer.opacity)) {
                layer.opacity = std::clamp(layer.opacity, 0.0, 1.0);
            }
        }
        if (!normalized.source && normalized.layers.empty()) {
            normalized.blank = true;
        }
        auto built = MultithreadedRendering::RenderSnapshotBuilder::build(normalized, ++impl_->sequence, 0);
        if (!built.snapshot) {
            throw std::invalid_argument(built.diagnostics.front());
        }
        const auto& request = *built.snapshot;
        if (request.plan) {
            require(
                supportedColorSettings(request.plan->colorSettings) &&
                    request.plan->colorSettings.configId == color::kConfigId,
                "Unsupported composition color settings"
            );
        }
        const auto& settings = request.settings;
        const AVRational timeBase = settings.timeBase().toAVRational();
        VkExtent2D canvas{static_cast<uint32_t>(settings.width()), static_cast<uint32_t>(settings.height())};
        if (request.sourceMode && request.source) {
            canvas = {
                static_cast<uint32_t>(request.source->get()->width),
                static_cast<uint32_t>(request.source->get()->height)
            };
        }
        if (request.previewDivisor > 1) {
            canvas.width = std::max(1u, canvas.width / request.previewDivisor);
            canvas.height = std::max(1u, canvas.height / request.previewDivisor);
        }
        auto layers = request.layers;
        if (layers.empty() && request.source) {
            MultithreadedRendering::SnapshotLayer layer{
                request.source, {}, request.clipId, request.clipLocalFrame, 1.0
            };
            if (request.plan && !request.sourceMode) {
                const auto samples = request.plan->videoSamplesAt(request.targetFrame);
                for (const auto& sample : samples) {
                    const auto& track = request.plan->tracks[sample.trackIndex];
                    const auto& clip = track.clips[sample.clipIndex];
                    if (!request.clipId.empty() && request.clipId != clip.id) {
                        continue;
                    }
                    layer.trackId = track.id;
                    layer.clipId = clip.id;
                    layer.clipLocalFrame = sample.clipLocalFrame;
                    layer.opacity = clip.visualSnapshot.opacity;
                    break;
                }
            }
            layers.push_back(std::move(layer));
        }
        const bool reuseAppearance =
            submitted.immutablePlan && impl_->appearancePlan == submitted.immutablePlan;
        std::map<const CompositionClip*, PreparedClipAppearance> preparedAppearance;
        if (request.plan && !request.sourceMode && !reuseAppearance) {
            for (const auto& track : request.plan->tracks) {
                if (track.type != ClipType::Video) {
                    continue;
                }
                for (const auto& clip : track.clips) {
                    if (!parseBlendMode(clip.visualSnapshot.blendMode)) {
                        throw std::runtime_error(
                            "Unsupported clip appearance blend mode: " +
                            clip.visualSnapshot.blendMode.value_or("<unset>")
                        );
                    }
                    std::string appearanceError;
                    if (!prepareClipAppearance(
                            clip.visualSnapshot, preparedAppearance[&clip], &appearanceError
                        )) {
                        throw std::runtime_error(
                            "Invalid clip appearance: " + clip.id + ": " + appearanceError
                        );
                    }
                }
            }
        }
        if (submitted.immutablePlan && !request.sourceMode && !reuseAppearance) {
            impl_->appearanceTracks = std::move(preparedAppearance);
            impl_->appearancePlan = submitted.immutablePlan;
        }
        const auto& appearanceTracks = submitted.immutablePlan ? impl_->appearanceTracks : preparedAppearance;

        struct Contribution {
            MultithreadedRendering::SnapshotLayer layer;
            const CompositionClip* clip;
            BlendMode mode;
            SampledClipAppearance appearance;
        };

        std::vector<Contribution> contributions;
        const auto active = request.plan ? request.plan->videoSamplesAt(request.targetFrame)
                                         : std::vector<CompositionSample>{};
        if (!request.blank) {
            for (auto layer : layers) {
                if (!layer.frame) {
                    continue;
                }
                const CompositionClip* clip = nullptr;
                int64_t localFrame = layer.clipLocalFrame;
                if (request.plan && !request.sourceMode) {
                    for (const auto& sample : active) {
                        const auto& track = request.plan->tracks[sample.trackIndex];
                        const auto& candidate = track.clips[sample.clipIndex];
                        if (!track.hidden && !sample.hidden && track.id == layer.trackId &&
                            candidate.id == layer.clipId) {
                            clip = &candidate;
                            localFrame = sample.clipLocalFrame;
                            break;
                        }
                    }
                    if (!clip) {
                        continue;
                    }
                }
                if (request.plan && request.sourceMode && !layer.clipId.empty()) {
                    for (const auto& track : request.plan->tracks) {
                        for (const auto& candidate : track.clips) {
                            if (candidate.id == layer.clipId) {
                                clip = &candidate;
                                break;
                            }
                        }
                    }
                }
                SampledClipAppearance appearance;
                if (clip && !request.sourceMode) {
                    std::string appearanceError;
                    const bool sampled =
                        appearanceTracks.at(clip).sample(localFrame, appearance, &appearanceError);
                    require(
                        sampled, appearanceError.empty() ? "Invalid clip appearance" : appearanceError.c_str()
                    );
                    if (clip->visualSnapshot.opacityTrack) {
                        layer.opacity = appearance.opacity;
                    }
                    require(std::isfinite(layer.opacity), "Layer opacity must be finite");
                    layer.opacity = std::clamp(layer.opacity, 0.0, 1.0);
                    if (request.strict) {
                        require(
                            appearance.transform.rotationX == 0.0 && appearance.transform.rotationY == 0.0,
                            "Unsupported 3D clip rotation"
                        );
                    }
                } else {
                    require(std::isfinite(layer.opacity), "Layer opacity must be finite");
                    layer.opacity = std::clamp(layer.opacity, 0.0, 1.0);
                }
                if (layer.opacity == 0.0) {
                    continue;
                }
                const auto mode = clip && !request.sourceMode
                                      ? *parseBlendMode(clip->visualSnapshot.blendMode)
                                      : BlendMode::Normal;
                contributions.push_back({std::move(layer), clip, mode, appearance});
            }
        }
        if (request.plan && !request.sourceMode) {
            const auto rank = [&](const Contribution& contribution) {
                return std::find_if(
                           request.plan->tracks.begin(), request.plan->tracks.end(),
                           [&](const auto& track) { return track.id == contribution.layer.trackId; }
                       ) -
                       request.plan->tracks.begin();
            };
            std::stable_sort(contributions.begin(), contributions.end(), [&](const auto& a, const auto& b) {
                return rank(a) < rank(b);
            });
        }
        impl_->textures->beginFrame();
        color::TransformPlan plan;
        bool finishedRec709 = !contributions.empty();
        std::string inputPath;
        FrameGraph graph(*impl_->session);
        const ops::ImageSpec target{
            {{canvas.width, canvas.height, 1},
             rhi::Format::RGBA16F,
             rhi::Usage::Sampled | rhi::Usage::Storage},
            {color::kWorkingSpace, rg::AlphaMode::Straight}
        };
        auto result = graph.expansion().compute("Black canvas", "generator.black", {}, target);
        auto interpret = [&](const Contribution& contribution,
                             const std::shared_ptr<const VideoFrame>& source) {
            require(!impl_->renderLease.key().generation || bool(impl_->renderLease), "Vulkan device lost");
            const auto* clip = contribution.clip;
            const auto* settings = request.plan ? &request.plan->colorSettings : nullptr;
            const auto inputPolicyVersion = settings ? settings->inputPolicyVersion : 2;
            // openSource builds a temporary clip without a manifest id. In the
            // source viewer the caller supplies that id separately.
            const auto& media = request.sourceMode && !request.sourceId.empty() ? request.sourceId
                                : clip                                          ? clip->mediaRef
                                                                                : request.sourceId;
            auto layer = color::resolveLayer(
                *impl_->colorPipeline, *source, settings, media,
                clip ? clip->visualSnapshot.mediaType : ClipType::Video, request.inputColorSpace
            );
            auto& selection = layer.selection;
            if (submitted.requireResolvedInput && selection.source == color::InputSelectionSource::Fallback) {
                throw std::runtime_error("Resolve input color space before export: " + media);
            }
            const auto* av = layer.pixels.get();
            VkExtent2D preview{};
            // A blend needs matching sample extents. Keep source pixels for
            // transformed layers and masks expressed in source coordinates.
            if ((submitted.preview || request.previewDivisor > 1) && !submitted.requireResolvedInput &&
                contribution.layer.nextWeight == 0 && contribution.appearance.transform == Transform{} &&
                contribution.appearance.crop == Crop{} &&
                (!clip || (!clip->visualSnapshot.edgeRounding && !clip->visualSnapshot.edgeSoftness))) {
                preview = canvas;
            }
            auto input =
                impl_->textures->toVulkan(av, impl_->renderLease, request.targetFrame, timeBase, preview);
            impl_->checkCancellation();
            if (input.host) {
                av = input.host.get();
            }
            Image working =
                graph.input(std::move(input.image), {selection.colorSpace, rg::AlphaMode::Straight});
            if (auto processor = impl_->colorPipeline->inputProcessor(layer)) {
                working = graph.color(working, *processor.gpuProgramSnapshot(), target.contract);
            }
            const auto repr = colorReprFromAvFrame(av);
            if (settings && settings->managedVideo()) {
                const auto& spec = selection.observedMetadata;
                const auto* desc = av_pix_fmt_desc_get(
                    spec.softwareFormat == AV_PIX_FMT_NONE ? spec.format : spec.softwareFormat
                );
                if (spec.colorRange == AVCOL_RANGE_UNSPECIFIED &&
                    selection.source == color::InputSelectionSource::Override) {
                    selection.warn(
                        color::InputIssue::MissingRange, repr.levels == PL_COLOR_LEVELS_FULL
                                                             ? "Source range unspecified, using full"
                                                             : "Source range unspecified, using limited"
                    );
                }
                if (repr.sys != PL_COLOR_SYSTEM_RGB && spec.colorSpace == AVCOL_SPC_UNSPECIFIED) {
                    selection.warn(
                        color::InputIssue::MissingMatrix,
                        "Source matrix unspecified, using " +
                            std::string(
                                repr.sys == PL_COLOR_SYSTEM_BT_2020_NC ? "BT.2020 NCL"
                                : repr.sys == PL_COLOR_SYSTEM_BT_709   ? "BT.709"
                                                                       : "BT.601"
                            )
                    );
                }
                if (spec.chromaLocation == AVCHROMA_LOC_UNSPECIFIED && desc &&
                    (desc->log2_chroma_w || desc->log2_chroma_h)) {
                    selection.warn(
                        color::InputIssue::MissingChroma, "Source chroma location unspecified, using left"
                    );
                }
            }
            if (submitted.diagnostics) {
                submitted.diagnostics->insert(
                    submitted.diagnostics->end(), selection.diagnostics.begin(), selection.diagnostics.end()
                );
            }
            plan.inputs.emplace_back(
                color::traceInput(
                    layer, source->colorSnapshot(), media, contribution.layer.clipId,
                    repr.levels == PL_COLOR_LEVELS_FULL ? ColorRange::Full : ColorRange::Limited
                )
            );
            const auto& metadata = selection.observedMetadata;
            const auto* formatName = av_get_pix_fmt_name(metadata.format);
            std::ostringstream path;
            const auto sourceId = !request.sourceId.empty() ? request.sourceId
                                  : clip ? (!clip->mediaRef.empty() ? clip->mediaRef : clip->sourcePath)
                                         : "<anonymous>";
            path << "source='" << sourceId << "' size=" << av->width << 'x' << av->height
                 << " pri=" << int(metadata.colorPrimaries) << " trc=" << int(metadata.colorTransfer)
                 << " matrix=" << int(metadata.colorSpace) << " range=" << int(metadata.colorRange)
                 << " format=" << int(metadata.format) << '(' << (formatName ? formatName : "unknown") << ')'
                 << " depth=" << metadata.bitDepth << " chroma=" << int(metadata.chromaLocation);
            if (input.dxgiFormat) {
                path << " dxgiFormat=" << input.dxgiFormat;
            }
            if (input.host) {
                path << " delivery=D3D11VA-host-Vulkan";
            }
            path << " effectiveRange=" << (repr.levels == PL_COLOR_LEVELS_FULL ? "full" : "limited");
            if (metadata.colorRange == AVCOL_RANGE_UNSPECIFIED) {
                path
                    << (repr.levels == PL_COLOR_LEVELS_FULL ? " (unspecified; RGB adapter uses full)"
                                                            : " (unspecified; adapter fallback limited)");
            }
            path << " effectiveMatrix=" << int(repr.sys) << " interpretedInput='" << selection.colorSpace
                 << "' selectionOrigin="
                 << (selection.source == color::InputSelectionSource::Override   ? "override"
                     : selection.source == color::InputSelectionSource::Metadata ? "metadata"
                                                                                 : "fallback")
                 << " policy=" << inputPolicyVersion << " working='" << color::kWorkingSpace << "'";
            if (!inputPath.empty()) {
                inputPath += " | ";
            }
            inputPath += path.str();
            finishedRec709 &= inputPolicyVersion == 2 && selection.colorSpace == color::kExportDisplay;
            return working;
        };
        auto prepare = [&](const Contribution& contribution) {
            const auto first = plan.inputs.size();
            const auto* clip = contribution.clip;
            auto working = interpret(contribution, contribution.layer.frame);
            if (contribution.layer.nextWeight > 0) {
                auto next = interpret(contribution, contribution.layer.nextFrame);
                auto spec = graph.spec(working);
                spec.texture.usage = rhi::Usage::Sampled | rhi::Usage::Storage;
                const float weight = float(contribution.layer.nextWeight);
                working = graph.expansion().compute(
                    "Linear frame blend", "temporal.interpolate", {working, next}, spec,
                    std::as_bytes(std::span{&weight, 1})
                );
                for (auto i = first; i < plan.inputs.size(); ++i) {
                    plan.inputs[i].steps.push_back(
                        {color::Transform::BlendSamples, color::TransformOwner::Berg, plan.result(),
                         plan.result()}
                    );
                }
            }
            if (clip) {
                grade::CompiledGrade compiled;
                const bool compiledOk = grade::GradeCompiler::compile(
                    clip->visualSnapshot, contribution.layer.clipLocalFrame, compiled, error,
                    {request.strict}, impl_->colorPipeline.get(), &request.plan->gradeLuts
                );
                require(compiledOk, error && !error->empty() ? error->c_str() : "Grade compile failed");
                if (submitted.diagnostics) {
                    for (const auto& diagnostic : compiled.diagnostics) {
                        submitted.diagnostics->push_back(diagnostic.message);
                    }
                }
                if (!compiled.neutral()) {
                    impl_->checkCancellation();
                    working = graph.effects(working, compiled.document);
                    for (auto i = first; i < plan.inputs.size(); ++i) {
                        auto& trace = plan.inputs[i];
                        for (const auto& stage : compiled.stages) {
                            trace.grade(stage.colorSpace);
                        }
                        trace.changeGradeDomain(color::kWorkingSpace);
                    }
                }
            }
            return working;
        };
        for (auto it = contributions.rbegin(); it != contributions.rend(); ++it) {
            impl_->checkCancellation();
            const auto* av = it->layer.frame->get();
            const double sar = av->sample_aspect_ratio.num > 0 && av->sample_aspect_ratio.den > 0
                                   ? av_q2d(av->sample_aspect_ratio)
                                   : 1.0;
            const auto* clip = !request.sourceMode && it->clip ? &it->clip->visualSnapshot : nullptr;
            const double rounding = clip ? clip->edgeRounding : 0;
            const double softness = clip ? clip->edgeSoftness : 0;
            const auto& t = it->appearance.transform;
            const auto& crop = it->appearance.crop;
            const double w = av->width, h = av->height;
            const auto geometry = layerGeometry(t, canvas.width, canvas.height, w, h, sar);
            if (!geometry.visible) {
                continue;
            }
            auto layer = prepare(*it);
            const bool affine = t != Transform{} || crop != Crop{} || rounding || softness ||
                                w != canvas.width || h != canvas.height || sar != 1.0;
            if (affine) {
                const auto size = graph.spec(layer).texture.size;
                const double halfW = size.width * (1 - crop.left - crop.right) * 0.5;
                const double halfH = size.height * (1 - crop.top - crop.bottom) * 0.5;
                const double edge = std::min(halfW, halfH);
                ops::LayerMask mask{
                    {float(size.width * crop.left + halfW), float(size.height * crop.top + halfH),
                     float(halfW), float(halfH)},
                    float(rounding * edge),
                    float(softness * edge)
                };
                layer = ops::prepareLayer(
                    graph.expansion(), layer, graph.spec(layer), mask,
                    uint32_t(std::clamp(std::ceil(geometry.width), 1.0, w)),
                    uint32_t(std::clamp(std::ceil(geometry.height), 1.0, h))
                );
            }
            result = ops::compositeLayer(
                graph.expansion(), result, layer, target,
                {geometry.sourceX, geometry.sourceY, float(it->layer.opacity), int32_t(it->mode), affine,
                 affine}
            );
        }
        impl_->runtime.time = {
            request.targetFrame, timeBase.num, timeBase.den, request.targetFrame,
            double(request.targetFrame) * timeBase.num / timeBase.den
        };
        std::map<VkImage, Image> imported;
        for (const auto& [key, frame] : impl_->auxiliary) {
            const auto ref = FrameAccess::image(frame);
            auto [it, fresh] = imported.try_emplace(ref.image);
            if (fresh) {
                rhi::TextureDescriptor desc{
                    {ref.extent.width, ref.extent.height, 1},
                    ref.contract.format,
                    rhi::Usage::Sampled | rhi::Usage::Storage
                };
                it->second = graph.input(
                    rhi::borrowSynchronous(ref, desc, false), {"ACEScg", rg::AlphaMode::Straight}
                );
            }
            graph.setExternalInput(key.first, key.second, it->second);
        }
        result = graph.effects(
            result, impl_->graphDocument,
            [&](const auto& from, const auto& to) {
                return impl_->colorPipeline->processor(from, to).gpuProgramSnapshot();
            },
            &impl_->runtime
        );
        impl_->checkCancellation();
        ColorOutputRequest resolved;
        plan.composite();
        if (output) {
            result = impl_->appendOutput(graph, result, *output, finishedRec709, resolved, plan);
        }
        const auto extent = graph.spec(result).texture.size;
        auto composite =
            impl_->allocate({extent.width, extent.height}, plan.contract(), request.targetFrame, timeBase);
        graph.renderTo(
            result, rhi::borrowDestination(FrameAccess::image(composite), graph.outputSpec(result).texture),
            impl_->cancelled
        );
        composite.complete();
        impl_->textures->finishFrame();
        impl_->checkCancellation();
        composite.metadata().inputPath = std::move(inputPath);
        composite.metadata().finishedRec709 = finishedRec709;
        composite.metadata().plan = std::move(plan);
        if (output) {
            composite.metadata().outputSelection = std::move(resolved);
            impl_->reportColorPath(composite.metadata().inputPath, composite.metadata().outputSelection);
        }
        return composite;
    } catch (const resource::ResourceBusy& e) {
        impl_->textures->finishFrame();
        if (submitted.preview) {
            submitted.preview->resourceBusy = true;
        }
        if (error) {
            *error = e.what();
        }
        return {};
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return {};
    }
}

RenderedFrame
RenderEngine::output(const RenderedFrame& input, const ColorOutputRequest& request, std::string* error) {
    try {
        impl_->check();
        impl_->checkCancellation();
        require(
            input && !input.outputReady() && FrameAccess::image(input).contract == kWorkingImageContract,
            "Output requires ACEScg image"
        );
        auto plan = input.colorPlan();
        ColorOutputRequest resolved;
        FrameGraph graph(*impl_->session);
        auto extent = FrameAccess::image(input).extent;
        auto source = graph.input(
            rhi::borrowImage(
                FrameAccess::image(input),
                {{extent.width, extent.height, 1}, rhi::Format::RGBA16F, rhi::Usage::Sampled}, [](auto) {}
            ),
            {color::kWorkingSpace, rg::AlphaMode::Straight}
        );
        auto result =
            impl_->appendOutput(graph, source, request, input.metadata().finishedRec709, resolved, plan);
        auto frame = impl_->allocate(extent, plan.contract(), input.position(), input.metadata().timeBase);
        graph.renderTo(
            result, rhi::borrowDestination(FrameAccess::image(frame), graph.spec(result).texture),
            impl_->cancelled
        );
        frame.complete();
        impl_->checkCancellation();
        frame.metadata().plan = std::move(plan);
        frame.metadata().outputSelection = std::move(resolved);
        frame.metadata().inputPath = input.metadata().inputPath;
        impl_->reportColorPath(frame.metadata().inputPath, frame.metadata().outputSelection);
        return frame;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return {};
    }
}

std::shared_ptr<AVFrame>
RenderEngine::download(const RenderedFrame& input, DownloadFormat format, std::string* error) {
    try {
        impl_->check();
        impl_->checkCancellation();
        require(static_cast<bool>(input), "Download needs owned frame");
        const auto image = FrameAccess::image(input);
        auto download = interop::TextureTransferRegistry::create<interop::ITextureDownload>(
            interop::TextureApi::Vulkan, interop::TextureApi::Cpu, interop::DownloadDesc{1}
        );
        const auto view = download->submit(input)();
        impl_->checkCancellation();

        AVFrame* raw = av_frame_alloc();
        require(raw != nullptr, "Cannot allocate download frame");
        auto frame = std::shared_ptr<AVFrame>(raw, [](AVFrame* p) { av_frame_free(&p); });

        raw->width = image.extent.width;
        raw->height = image.extent.height;
        raw->format = format == DownloadFormat::RgbaFloat ? AV_PIX_FMT_RGBAF32 : AV_PIX_FMT_RGBA64;
        raw->pts = input.position();
        raw->duration = 1;
        raw->time_base = input.metadata().timeBase;
        raw->sample_aspect_ratio = {1, 1};
        raw->color_range = AVCOL_RANGE_JPEG;
        raw->colorspace = AVCOL_SPC_RGB;
        const bool linearVideo = input.outputSelectionMetadata().video.enabled;
        raw->color_primaries = linearVideo ? AVCOL_PRI_BT2020 : AVCOL_PRI_UNSPECIFIED;
        raw->color_trc = input.encoded() && !linearVideo ? AVCOL_TRC_UNSPECIFIED : AVCOL_TRC_LINEAR;
        require(allocatePooledFrame(*raw, "render download"), "Cannot allocate download pixels");

        const auto* halves = reinterpret_cast<const uint16_t*>(view->data[0]);

        for (uint32_t y = 0; y < image.extent.height; ++y) {
            for (uint32_t x = 0; x < image.extent.width * 4; ++x) {
                const float value = halfToFloat(halves[static_cast<size_t>(y) * image.extent.width * 4 + x]);

                if (format == DownloadFormat::RgbaFloat) {
                    reinterpret_cast<float*>(raw->data[0] + y * raw->linesize[0])[x] = value;
                } else {
                    reinterpret_cast<uint16_t*>(raw->data[0] + y * raw->linesize[0])[x] =
                        static_cast<uint16_t>(std::lround(
                            std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, 1.0f) * 65535.0f
                        ));
                }
            }
        }

        return frame;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return {};
    }
}

bool RenderEngine::setEffectGraphSnapshot(const EffectGraph& document, std::string* error) {
    try {
        impl_->check();
        if (!document.nodes().empty() && !document.validate(error)) {
            return false;
        }
        impl_->graphDocument = document;
        impl_->auxiliary.clear();
        impl_->runtime.reset();
        return true;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return false;
    }
}

EffectGraph RenderEngine::effectGraphSnapshot() const {
    return impl_->graphDocument;
}

EffectRuntime& RenderEngine::effectRuntime() {
    impl_->check();
    return impl_->runtime;
}

bool RenderEngine::setNodeEnabled(uint64_t id, bool value) {
    impl_->check();
    return impl_->graphDocument.setEnabled(id, value);
}

bool RenderEngine::setNodeVisible(uint64_t id, bool value) {
    impl_->check();
    return impl_->graphDocument.setVisible(id, value);
}

bool RenderEngine::setExternalInput(uint64_t id, uint32_t index, RenderedFrame frame) {
    impl_->check();
    auto node = impl_->graphDocument.node(id);
    if (!node || !node->extension || index >= node->extension->extras.size()) {
        return false;
    }
    if (!frame) {
        impl_->auxiliary.erase({id, index});
        return true;
    }
    auto& d = *node->extension;
    auto ref = FrameAccess::image(frame);
    if (frame.outputReady() || ref.contract != kWorkingImageContract ||
        (d.width && d.width != ref.extent.width) || (d.height && d.height != ref.extent.height)) {
        return false;
    }
    impl_->auxiliary[{id, index}] = std::move(frame);
    return true;
}

bool RenderEngine::setNodeParameter(uint64_t id, const std::string& name, float value) {
    impl_->check();
    const auto* node = impl_->graphDocument.node(id);
    if (!node || !std::isfinite(value)) {
        return false;
    }
    auto it = node->parameter.find(name);
    if (it != node->parameter.end() && std::holds_alternative<bool>(it->second)) {
        if (value != 0 && value != 1) {
            return false;
        }
        return impl_->graphDocument.updateParameter(id, {{name, value != 0}});
    }
    if (it != node->parameter.end() && std::holds_alternative<int32_t>(it->second)) {
        if (double(value) < INT32_MIN || double(value) > INT32_MAX || value != std::floor(value)) {
            return false;
        }
        return impl_->graphDocument.updateParameter(id, {{name, int32_t(value)}});
    }
    return impl_->graphDocument.updateParameter(id, {{name, value}});
}

} // namespace heisenberg::renderer
