#include <ResourceSystem/Runtime/LibPlacebo/PlaceboSession.hpp>
#include <RenderEngine/Interop/FrameAccess.hpp>
#include <MultiMedia/Video/PooledFrame.hpp>
#include <ResourceSystem/Runtime/Vulkan/VulkanContext.hpp>
#include <ResourceSystem/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>
#include <Utiles/Performance/IPerformance.hpp>
#include "RenderEngine.hpp"
#include "Backend/RenderBackendAccess.hpp"
#include <ResourceSystem/ResourceSystem.hpp>
#include <RenderEngine/Readback/ReadbackMemory.hpp>
#include "Color/ColorConfiguration.hpp"
#include "Color/ColorSpaceUtils.hpp"
#include <Composition/EffectGraph/EffectGraph.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImageResource.hpp>
#include "Backend/LibPlacebo/PlaceboRenderer.hpp"
#include "Presentation/SwapChain.hpp"
#include "Presentation/VideoPresenter.hpp"
#include <ResourceSystem/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <ResourceSystem/Runtime/D3D11/D3D11Context.hpp>
#include <wrl/client.h>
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
#include <RenderEngine/ImageInput/SoftwareFrameUploader.hpp>
#include <RenderEngine/Interop/D3D11VulkanInterop.hpp>
#include <ResourceSystem/Runtime/Vulkan/VulkanQueueSync.hpp>
#include <Utiles/Logger/Logger.hpp>
#include <volk.h>

extern "C" {
#include <libavutil/pixdesc.h>
#include <libavutil/hwcontext.h>
}

#include <d3d11.h>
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
constexpr VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

pl_frame rgb(pl_tex texture, int w, int h) {
    pl_frame frame{}; frame.num_planes = 1;
    frame.planes[0].texture = texture; frame.planes[0].components = 4;
    for (int i = 0; i < 4; ++i) frame.planes[0].component_mapping[i] = i;
    frame.repr.sys = PL_COLOR_SYSTEM_RGB; frame.repr.levels = PL_COLOR_LEVELS_FULL;
    frame.repr.alpha = PL_ALPHA_INDEPENDENT; frame.color = workingColorSpace();
    frame.crop = {0, 0, static_cast<float>(w), static_cast<float>(h)}; return frame;
}

pl_tex wrap(pl_gpu gpu, const VulkanImageRef& image) {
    pl_vulkan_wrap_params params{}; params.image = image.image;
    params.width = static_cast<int>(image.extent.width); params.height = static_cast<int>(image.extent.height);
    params.format = image.vkFormat; params.usage = image.usage;
    auto tex = pl_vulkan_wrap(gpu, &params); require(tex != nullptr, "Cannot wrap renderer image");
    pl_vulkan_release_params release{}; release.tex = tex; release.layout = image.layout;
    release.qf = image.queueFamilyIndex; release.semaphore.sem = image.ready.semaphore; release.semaphore.value = image.ready.value;
    pl_vulkan_release_ex(gpu, &release); return tex;
}


float halfToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 31, mantissa = h & 1023, bits;
    if (exp == 0) {
        if (mantissa == 0) bits = sign;
        else { int e = -14; while (!(mantissa & 1024)) { mantissa <<= 1; --e; }
            bits = sign | static_cast<uint32_t>(e + 127) << 23 | (mantissa & 1023) << 13; }
    } else if (exp == 31) bits = sign | 0x7f800000u | mantissa << 13;
    else bits = sign | (exp + 112) << 23 | mantissa << 13;
    float value; std::memcpy(&value, &bits, sizeof(value)); return value;
}

}

struct RenderEngine::Impl {
    using InteropKey = std::tuple<int, int, size_t>;
    uint64_t sequence = 0;

    // Declared first so all dependent resources die before the imported context.
    resource::DeviceLease renderLease,decodeLease;
    std::shared_ptr<PlaceboGpuContext> contextLease;
    pl_gpu gpu = nullptr;
    pl_vulkan vulkan = nullptr;
    VulkanImageContext context;
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;

    std::unique_ptr<SoftwareFrameUploader> software;
    std::unique_ptr<PlaceboRenderer> placeboRenderer;
    std::unique_ptr<VideoPresenter> presenter;
    std::unique_ptr<color::ColorConfiguration> colorPipeline;
    std::map<InteropKey, std::shared_ptr<D3D11VulkanInterop>> interops;
    std::unique_ptr<RenderSession> session;
    EffectGraph graphDocument;
    EffectRuntime runtime;
    std::map<std::pair<uint64_t,uint32_t>,RenderedFrame> auxiliary;

    std::shared_ptr<const CompositionPlan> appearancePlan;
    std::map<const CompositionClip*, PreparedClipAppearance> appearanceTracks;
    std::thread::id owner;
    std::function<bool()> cancelled;
    bool cancellationObserved = false;
    std::vector<std::string> reportedColorPaths;

    ~Impl() {
        if (!gpu) return;
        check();
        presenter.reset();
        pl_gpu_finish(gpu);
        synchronizedQueueWaitIdle(context.queue);
    }

    std::shared_ptr<D3D11VulkanInterop> interopFor(InteropKey key) {
        const auto found = interops.find(key);
        if (found != interops.end()) {
            return found->second;
        }

        auto next = std::make_shared<D3D11VulkanInterop>();
        if (!next->init(d3dDevice.Get(), d3dContext.Get(), context.device, context.physicalDevice,
                        context.queue, context.queueFamilyIndex, std::get<0>(key), std::get<1>(key)))
            return {};
        return interops.emplace(key, std::move(next)).first->second;
    }

    Image appendOutput(FrameGraph& graph, Image source, const ColorOutputRequest& request,
                       bool finishedRec709, ColorOutputRequest& resolved) {
        if (request.colorSpace.empty()) {
            resolved.display = request.display.empty() ? color::kPreviewDisplay : request.display;
            resolved.view = request.view.empty() ? color::kOutputView : request.view;
        } else resolved.colorSpace = request.colorSpace;
        if (request.intent == ColorOutputIntent::CodePreserving && finishedRec709 &&
            resolved.colorSpace.empty() && resolved.display == color::kPreviewDisplay && resolved.view == color::kColorimetricView) {
            resolved.display = color::kExportDisplay;
            resolved.intent = ColorOutputIntent::CodePreserving;
        }
        auto processor = resolved.colorSpace.empty()
            ? colorPipeline->displayProcessor(color::kWorkingSpace,resolved.display,resolved.view)
            : colorPipeline->processor(color::kWorkingSpace,resolved.colorSpace);
        return graph.color(source,*processor.gpuProgramSnapshot(),
            {resolved.colorSpace.empty() ? resolved.display : resolved.colorSpace,rg::AlphaMode::Straight});
    }

    void reportColorPath(const std::string& input, const ColorOutputRequest& output) {
        if (input.empty()) return; // blank frames have no source interpretation
        const auto path = input + " outputDisplay='" + output.display + "' outputView='"
            + output.view + "' outputColorSpace='" + output.colorSpace + "' presentationIntent="
            + (output.intent == ColorOutputIntent::CodePreserving ? "SDR video code-preserving preview" : "colorimetric");
        const auto found = std::find(reportedColorPaths.begin(), reportedColorPaths.end(), path);
        if (found != reportedColorPaths.end()) {
            std::rotate(found, found + 1, reportedColorPaths.end());
            return;
        }
        if (reportedColorPaths.size() == 64) reportedColorPaths.erase(reportedColorPaths.begin());
        reportedColorPaths.push_back(path);
        LOG_INFO("RenderEngine color path: {}", path);
    }

    void observeCancellation() {
        if (cancelled && cancelled()) cancellationObserved = true;
    }

    void checkCancellation() {
        require(!renderLease.key().generation || bool(renderLease), "Vulkan device lost");
        observeCancellation();
        require(!cancellationObserved, "Rendering cancelled");
    }

    void checkGpu(VkResult status, const char* operation) const {
        if (status == VK_ERROR_DEVICE_LOST && renderLease.key().generation)
            resource::applicationResources().reportFailure(renderLease.key(), status, operation);
        require(status == VK_SUCCESS, operation);
    }

    void waitGpu(VulkanSyncPoint point) {
        if (!point.valid()) return;
        VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        info.semaphoreCount = 1; info.pSemaphores = &point.semaphore; info.pValues = &point.value;
        VkResult status;
        do { observeCancellation(); status = vkWaitSemaphores(context.device, &info, 10'000'000); }
        while (status == VK_TIMEOUT);
        checkGpu(status, "Renderer timeline wait failed");
    }

    void check() const {
        require(gpu && owner == std::this_thread::get_id(), "RenderEngine requires its initializing worker");
    }

    RenderedFrame allocate(VkExtent2D extent, GraphImageContract contract, int64_t position, AVRational timeBase) {
        return FrameAccess::create(context, extent, imageUsage, contract, position, timeBase);
    }

    void commands(const std::function<void(VkCommandBuffer)>& record) {
        VkCommandPool pool = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE;
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = context.queueFamilyIndex;
        require(vkCreateCommandPool(context.device, &pi, nullptr, &pool) == VK_SUCCESS, "Cannot create command pool");
        try {
            VkCommandBuffer cmd; VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
            require(vkAllocateCommandBuffers(context.device, &ai, &cmd) == VK_SUCCESS, "Cannot allocate command buffer");
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            require(vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS, "Cannot begin commands"); record(cmd);
            require(vkEndCommandBuffer(cmd) == VK_SUCCESS, "Cannot end commands");
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; require(vkCreateFence(context.device, &fi, nullptr, &fence) == VK_SUCCESS, "Cannot create fence");
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
            checkGpu(synchronizedQueueSubmit(context.queue, 1, &si, fence), "Renderer submit failed");
            VkResult status;
            do { observeCancellation(); status = vkWaitForFences(context.device, 1, &fence, VK_TRUE, 10'000'000); }
            while (status == VK_TIMEOUT);
            checkGpu(status, "Renderer fence failed");
            checkCancellation();
        } catch (...) { if (fence) vkDestroyFence(context.device, fence, nullptr); vkDestroyCommandPool(context.device, pool, nullptr); throw; }
        vkDestroyFence(context.device, fence, nullptr); vkDestroyCommandPool(context.device, pool, nullptr);
    }

    static void barrier(VkCommandBuffer cmd, VulkanImageRef image, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = from; b.newLayout = to;
        b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image.image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    void unpack(const pl_frame& input, RenderedFrame& output) {
        const auto image = FrameAccess::image(output);
        auto texture = wrap(gpu, image);
        auto target = rgb(texture,image.extent.width,image.extent.height);
        auto source = input;
        source.color = target.color;
        pl_render_params params = pl_render_default_params;
        params.disable_linear_scaling = true;
        params.background = PL_CLEAR_SKIP;
        params.border = PL_CLEAR_COLOR;
        params.background_transparency = 1.0f;
        const bool ok = placeboRenderer->render(&source, &target, &params);

        // Hand off directly to the graph. Its import waits on this timeline.
        // The frame also owns the signal when recording is cancelled early.
        const auto ready = FrameAccess::completionSignal(output);
        pl_vulkan_hold_params hold{};
        hold.tex = texture;
        hold.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        hold.qf = image.queueFamilyIndex;
        hold.semaphore = {ready.semaphore, ready.value};
        const bool held = pl_vulkan_hold_ex(gpu, &hold);
        if (held) {
            pl_gpu_flush(gpu);
            output.publish();
        } else {
            // No signal will be available to protect the underlying allocation.
            pl_gpu_finish(gpu);
        }
        pl_tex_destroy(gpu, &texture);
        require(held && ok, "libplacebo unpack failed");
        checkCancellation();
    }

};

RenderEngine::RenderEngine() : impl_(std::make_unique<Impl>()) {}

RenderEngine::~RenderEngine() = default;

resource::DeviceKey RenderEngine::deviceKey() const { return impl_->renderLease.key(); }

bool RenderEngine::initialize(std::string* error) {
    try {
        auto lease = resource::applicationResources().videoDevice(resource::Api::Vulkan);
        if (!lease) throw std::runtime_error("Vulkan acquisition failed: " + lease.detail);
        auto context = resource::borrowPlaceboGpu(lease.value);
        if (!RenderBackendAccess::initialize(*this, context->plGpu(), context->plVulkan(), nullptr, nullptr, error))
            return false;
        impl_->renderLease = std::move(lease.value);
        impl_->contextLease = std::move(context);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

bool RenderBackendAccess::initialize(RenderEngine& engine, pl_gpu gpu, pl_vulkan vk, ID3D11Device* device, ID3D11DeviceContext* context, std::string* error) {
    auto& impl_ = engine.impl_;
    if (impl_->gpu) {
        if (error) *error = "RenderEngine is already initialized";
        return false;
    }
    try {
        require(gpu && vk, "RenderEngine needs an external GPU context");
        auto nativeContext = VulkanContext::shared();
        auto& shared = *nativeContext;
        require(vk->device == VkDevice(shared.device()) && vk->queue_graphics.index == shared.graphicsQueueFamily(),
                "RenderEngine needs the shared device and graphics queue for image sharing");
        impl_->gpu = gpu; impl_->vulkan = vk; impl_->owner = std::this_thread::get_id();
        impl_->context.instance = vk->instance; impl_->context.device = vk->device; impl_->context.physicalDevice = vk->phys_device; impl_->context.queueFamilyIndex = vk->queue_graphics.index;
        vkGetDeviceQueue(vk->device,vk->queue_graphics.index,0,&impl_->context.queue); impl_->d3dDevice = device; impl_->d3dContext = context;
        impl_->software = std::make_unique<SoftwareFrameUploader>(gpu);
        impl_->placeboRenderer = std::make_unique<PlaceboRenderer>(gpu);
        impl_->colorPipeline = std::make_unique<color::ColorConfiguration>();
        impl_->session = std::make_unique<RenderSession>();
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        engine.shutdown();
        return false;
    }
}

bool RenderEngine::attachSurface(void* nativeSurface, int width, int height, std::string* error) {
    try {
        impl_->check();
        require(nativeSurface != nullptr, "Missing native surface");
        detachSurface();
        auto chain = std::make_unique<SwapChain>();
        require(chain->initialize(impl_->vulkan, impl_->context.instance, nativeSurface, width, height),
                "SwapChain initialization failed");
        auto presenter = std::make_unique<VideoPresenter>();
        require(presenter->initialize(impl_->gpu, impl_->vulkan, std::move(chain), width, height),
                "VideoPresenter initialization failed");
        impl_->presenter = std::move(presenter);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

void RenderEngine::prepareColorWheels(const std::function<void(std::function<void()>)>& postToRenderThread) {
    impl_->check();
    // All three wheels share one shader and a pair of color conversions.
    const auto space = grade::kColorGradeAuxiliarySpace;
    impl_->session->prepareColorProgram(
        impl_->colorPipeline->processor(color::kWorkingSpace, space).gpuProgramSnapshot(), postToRenderThread);
    impl_->session->prepareColorProgram(std::make_shared<const effects::GpuProgram>(
        grade::makeColorGradeGpuProgram({}, grade::ColorGradeProgramDomain::Auxiliary)), postToRenderThread);
    impl_->session->prepareColorProgram(
        impl_->colorPipeline->processor(space, color::kWorkingSpace).gpuProgramSnapshot(), postToRenderThread);
}

bool RenderEngine::hasSurface() const {
    return impl_->presenter != nullptr;
}

void RenderEngine::detachSurface() {
    if (!hasSurface()) return;
    impl_->check();
    impl_->presenter.reset();
}

void RenderEngine::resize(int width, int height) {
    if (!hasSurface()) return;
    impl_->check();
    impl_->presenter->resize(width, height);
}

bool RenderEngine::present(const RenderedFrame& frame) {
    if (!hasSurface() || (impl_->renderLease.key().generation && !impl_->renderLease)) return false;
    impl_->check();
    return impl_->presenter->presentFrame(frame, *impl_->placeboRenderer);
}

void RenderEngine::setCancellation(std::function<bool()> cancelled) {
    impl_->check(); impl_->cancelled = std::move(cancelled); impl_->cancellationObserved = false;
}

void RenderEngine::shutdown() {
    if (!impl_->gpu) return;
    impl_->check();
    impl_ = std::make_unique<Impl>();
}

RenderedFrame RenderEngine::render(const CompositionPlan& plan, int64_t frame, const std::vector<CompositionVideoLayer>& layers, std::string* error) {
    RenderRequest request; request.plan = &plan; request.layers = layers;
    request.settings = plan.settings; request.targetFrame = frame; request.strict = true;
    return render(request,error);
}

RenderedFrame RenderEngine::render(const CompositionPlan& plan, int64_t frame, const std::shared_ptr<VideoFrame>& source, std::string* error) {
    std::vector<CompositionVideoLayer> layers;
    const auto samples = plan.videoSamplesAt(frame);
    if (source && !samples.empty()) {
        const auto& sample = samples.front();
        const auto& track = plan.tracks[sample.trackIndex];
        const auto& clip = track.clips[sample.clipIndex];
        layers.push_back({source,track.id,clip.id,sample.clipLocalFrame,clip.visualSnapshot.opacity});
    }
    return render(plan,frame,layers,error);
}

RenderedFrame RenderEngine::render(const RenderRequest& request, std::string* error) {
    return renderFrame(request, nullptr, error);
}

RenderedFrame RenderEngine::renderOutput(const RenderRequest& request, const ColorOutputRequest& output,
                                         std::string* error) {
    return renderFrame(request, &output, error);
}

RenderedFrame RenderEngine::renderFrame(const RenderRequest& submitted, const ColorOutputRequest* output,
                                        std::string* error) {
    try {
        impl_->check();
        impl_->checkCancellation();
        if (error) error->clear();
        auto normalized = submitted;
        // The public renderer saturates finite opacity. Snapshots themselves
        // always contain normalized values and reject NaN/Inf.
        for (auto& layer : normalized.layers)
            if (std::isfinite(layer.opacity)) layer.opacity = std::clamp(layer.opacity,0.0,1.0);
        if (!normalized.source && normalized.layers.empty()) normalized.blank = true;
        auto built = MultithreadedRendering::RenderSnapshotBuilder::build(normalized, ++impl_->sequence, 0);
        if (!built.snapshot) throw std::invalid_argument(built.diagnostics.front());
        const auto& request = *built.snapshot;
        if (request.plan)
            require(supportedColorSettings(request.plan->colorSettings) &&
                    request.plan->colorSettings.configId == color::kConfigId, "Unsupported composition color settings");
        const auto& settings = request.settings;
        const AVRational timeBase = settings.timeBase().toAVRational();
        VkExtent2D canvas{static_cast<uint32_t>(settings.width()),static_cast<uint32_t>(settings.height())};
        if (request.sourceMode && request.source) canvas = {static_cast<uint32_t>(request.source->get()->width),static_cast<uint32_t>(request.source->get()->height)};
        auto layers = request.layers;
        if (layers.empty() && request.source) {
            MultithreadedRendering::SnapshotLayer layer{request.source,{},request.clipId,request.clipLocalFrame,1.0};
            if (request.plan && !request.sourceMode) {
                const auto samples = request.plan->videoSamplesAt(request.targetFrame);
                for (const auto& sample : samples) {
                    const auto& track = request.plan->tracks[sample.trackIndex];
                    const auto& clip = track.clips[sample.clipIndex];
                    if (!request.clipId.empty() && request.clipId != clip.id) continue;
                    layer.trackId = track.id; layer.clipId = clip.id;
                    layer.clipLocalFrame = sample.clipLocalFrame; layer.opacity = clip.visualSnapshot.opacity;
                    break;
                }
            }
            layers.push_back(std::move(layer));
        }
        const bool reuseAppearance = submitted.immutablePlan &&
            impl_->appearancePlan == submitted.immutablePlan;
        std::map<const CompositionClip*, PreparedClipAppearance> preparedAppearance;
        if (request.plan && !request.sourceMode && !reuseAppearance) {
            for (const auto& track : request.plan->tracks) {
                if (track.type != ClipType::Video) continue;
                for (const auto& clip : track.clips) {
                    if (!parseBlendMode(clip.visualSnapshot.blendMode))
                        throw std::runtime_error("Unsupported clip appearance blend mode: "
                            + clip.visualSnapshot.blendMode.value_or("<unset>"));
                    std::string appearanceError;
                    if (!prepareClipAppearance(clip.visualSnapshot, preparedAppearance[&clip], &appearanceError))
                        throw std::runtime_error("Invalid clip appearance: " + clip.id + ": " + appearanceError);
                }
            }
        }
        if (submitted.immutablePlan && !request.sourceMode && !reuseAppearance) {
            impl_->appearanceTracks = std::move(preparedAppearance);
            impl_->appearancePlan = submitted.immutablePlan;
        }
        const auto& appearanceTracks = submitted.immutablePlan
            ? impl_->appearanceTracks : preparedAppearance;
        struct Contribution {
            MultithreadedRendering::SnapshotLayer layer;
            const CompositionClip* clip;
            BlendMode mode;
            SampledClipAppearance appearance;
        };
        std::vector<Contribution> contributions;
        const auto active = request.plan ? request.plan->videoSamplesAt(request.targetFrame) : std::vector<CompositionSample>{};
        if (!request.blank) for (auto layer : layers) {
            if (!layer.frame) continue;
            const CompositionClip* clip = nullptr;
            int64_t localFrame = layer.clipLocalFrame;
            if (request.plan && !request.sourceMode) {
                for (const auto& sample : active) {
                    const auto& track = request.plan->tracks[sample.trackIndex];
                    const auto& candidate = track.clips[sample.clipIndex];
                    if (!track.hidden && !sample.hidden && track.id == layer.trackId && candidate.id == layer.clipId) {
                        clip = &candidate;
                        localFrame = sample.clipLocalFrame;
                        break;
                    }
                }
                if (!clip) continue;
            }
            if (request.plan && request.sourceMode && !layer.clipId.empty()) {
                for (const auto& track : request.plan->tracks)
                    for (const auto& candidate : track.clips)
                        if (candidate.id == layer.clipId) { clip = &candidate; break; }
            }
            SampledClipAppearance appearance;
            if (clip && !request.sourceMode) {
                std::string appearanceError;
                const bool sampled = appearanceTracks.at(clip).sample(localFrame,appearance,&appearanceError);
                require(sampled,appearanceError.empty() ? "Invalid clip appearance" : appearanceError.c_str());
                if (clip->visualSnapshot.opacityTrack) layer.opacity = appearance.opacity;
                require(std::isfinite(layer.opacity), "Layer opacity must be finite");
                layer.opacity = std::clamp(layer.opacity,0.0,1.0);
                if (request.strict) {
                    require(appearance.transform.rotationX == 0.0 && appearance.transform.rotationY == 0.0,
                            "Unsupported 3D clip rotation");
                }
            } else {
                require(std::isfinite(layer.opacity), "Layer opacity must be finite");
                layer.opacity = std::clamp(layer.opacity,0.0,1.0);
            }
            if (layer.opacity == 0.0) continue;
            const auto mode = clip && !request.sourceMode
                ? *parseBlendMode(clip->visualSnapshot.blendMode) : BlendMode::Normal;
            contributions.push_back({std::move(layer),clip,mode,appearance});
        }
        if (request.plan && !request.sourceMode) {
            const auto rank = [&](const Contribution& contribution) {
                return std::find_if(request.plan->tracks.begin(),request.plan->tracks.end(),[&](const auto& track) {
                    return track.id == contribution.layer.trackId;
                }) - request.plan->tracks.begin();
            };
            std::stable_sort(contributions.begin(),contributions.end(),[&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        }
        std::set<Impl::InteropKey> activeInterops;
        std::map<std::pair<int,int>, size_t> extentUses;
        std::vector<RenderedFrame> unpackedFrames;
        bool finishedRec709 = !contributions.empty();
        std::string inputPath;
        FrameGraph graph(*impl_->session);
        const ops::ImageSpec target{
            {{canvas.width,canvas.height,1}, rhi::Format::RGBA16F, rhi::Usage::Sampled | rhi::Usage::Storage},
            {color::kWorkingSpace, rg::AlphaMode::Straight}};
        auto result = graph.expansion().compute("Black canvas", "generator.black", {}, target);
        auto prepare = [&](const Contribution& contribution) {
            require(!impl_->renderLease.key().generation || bool(impl_->renderLease),"Vulkan device lost");
            const auto& source = contribution.layer.frame;
            const auto* clip = contribution.clip;
            std::string overrideSpace = request.inputColorSpace;
            if (overrideSpace.empty() && clip && request.plan) { const auto found = request.plan->colorSettings.inputColorSpaces.find(clip->mediaRef); if (found != request.plan->colorSettings.inputColorSpaces.end()) overrideSpace = found->second; }
            const int inputPolicyVersion = request.plan ? request.plan->colorSettings.inputPolicyVersion : 2;
            const auto selection = impl_->colorPipeline->resolveInput(source->spec(),overrideSpace,inputPolicyVersion);
            if (submitted.diagnostics) submitted.diagnostics->insert(submitted.diagnostics->end(),selection.diagnostics.begin(),selection.diagnostics.end());
            const auto* av = source->get();
            const rhi::TextureDescriptor desc{{uint32_t(av->width), uint32_t(av->height), 1},
                                              rhi::Format::RGBA16F, rhi::Usage::Sampled};
            const rg::ImageContract encoded{selection.colorSpace, rg::AlphaMode::Straight};
            Image working;
            bool hostTransfer = false, gpuCopy = false;
            std::shared_ptr<AVFrame> readback;
            if (av->format == AV_PIX_FMT_D3D11 && impl_->renderLease.key().generation) {
                auto& resources = resource::applicationResources();
                if (!impl_->decodeLease) {
                    impl_->interops.clear();
                    impl_->decodeLease = resources.videoDevice(resource::Api::D3D11).value;
                    auto native = impl_->decodeLease.context<D3D11Context>();
                    require(native!=nullptr,"D3D11 device unavailable");
                    impl_->d3dDevice = native->device();
                    impl_->d3dContext = native->context();
                }
                require(av->data[0]!=nullptr,"Missing D3D11 texture");
                Microsoft::WRL::ComPtr<ID3D11Device> owner;
                reinterpret_cast<ID3D11Texture2D*>(av->data[0])->GetDevice(&owner);
                require(owner.Get()==impl_->d3dDevice.Get(),"Stale D3D11 surface generation");
                hostTransfer = impl_->decodeLease.key().id!=impl_->renderLease.key().id;
            }
            if (av->format == AV_PIX_FMT_D3D11 && !hostTransfer) {
                require(impl_->d3dDevice && impl_->d3dContext, "D3D11 source needs interop device");
                require(av->data[0] != nullptr, "D3D11 source needs a texture");
                const auto index = extentUses[{av->width,av->height}]++;
                const Impl::InteropKey key{av->width,av->height,index / D3D11VulkanInterop::poolSize};
                activeInterops.insert(key);
                auto interop = impl_->interopFor(key);
                D3D11_TEXTURE2D_DESC native{}; reinterpret_cast<ID3D11Texture2D*>(av->data[0])->GetDesc(&native); VulkanImageRef imported;
                gpuCopy = native.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                          native.Width != UINT(av->width) || native.Height != UINT(av->height);
                const bool importedOk = interop && (native.Format == DXGI_FORMAT_R16G16B16A16_FLOAT
                    ? interop->processRgbFrame(av,imported) : interop->processFrame(av,imported));
                if (!importedOk) {
                    impl_->interops.erase(key);
                    hostTransfer = true;
                } else {
                    rhi::TextureDescriptor sharedDesc{{imported.extent.width, imported.extent.height, 1},
                        rhi::Format::RGBA16F, rhi::Usage::Sampled | rhi::Usage::Storage};
                    working = graph.input(rhi::borrowImage(imported, sharedDesc, [interop, imported](auto done) {
                        interop->releaseFrame(imported, done);
                    }), encoded);
                }
            }
            if (hostTransfer) {
                auto& resources = resource::applicationResources();
                require(resources.config().host && av->hw_frames_ctx,"NoTransferPath");
                PERF_SCOPE("Resource.Transfer");
                auto fmt = reinterpret_cast<AVHWFramesContext*>(av->hw_frames_ctx->data)->sw_format;
                readback.reset(av_frame_alloc(),[](AVFrame* f){av_frame_free(&f);});
                require(bool(readback),"Readback frame allocation failed");
                auto* f = readback.get();
                f->format=fmt;
                f->width=av->width;
                f->height=av->height;
                require(allocatePooledFrame(*f,"D3D11 readback"),"Readback budget unavailable");
                require(av_hwframe_transfer_data(f,av,0)>=0 && av_frame_copy_props(f,av)>=0,
                        "D3D11 hardware readback failed");
                av=f;
            }
            if (av->format!=AV_PIX_FMT_D3D11) {
                auto contract = kWorkingImageContract;
                contract.primaries = effects::ColorPrimaries::unknown;
                contract.transfer = effects::ColorTransfer::unknown;
                auto& unpacked = unpackedFrames.emplace_back(impl_->allocate(
                    {desc.size.width,desc.size.height},contract,request.targetFrame,timeBase));
                auto uploaded = impl_->software->uploadAvFrame(av);
                require(uploaded != nullptr, "Cannot upload source frame");
                impl_->unpack(*uploaded,unpacked);
                working = graph.input(rhi::borrowImage(FrameAccess::image(unpacked),desc,[](auto) {}), encoded);
            }
            if (impl_->renderLease) {
                const bool hardware = hostTransfer || av->format==AV_PIX_FMT_D3D11;
                resource::applicationResources().recordTransfer(
                    hardware ? impl_->decodeLease.key() : resource::DeviceKey{},
                    hostTransfer ? resource::Transfer::Host :
                    gpuCopy ? resource::Transfer::Copy :
                    hardware ? resource::Transfer::Shared : resource::Transfer::Software);
            }
            if (selection.colorSpace != color::kWorkingSpace) {
                auto processor = impl_->colorPipeline->processor(selection.colorSpace, color::kWorkingSpace);
                working = graph.color(working, *processor.gpuProgramSnapshot(), target.contract);
            }
            if (clip) {
                grade::CompiledGrade compiled;
                const bool compiledOk = grade::GradeCompiler::compile(clip->visualSnapshot,contribution.layer.clipLocalFrame,compiled,error,{request.strict},impl_->colorPipeline.get(), &request.plan->gradeLuts);
                require(compiledOk, error && !error->empty() ? error->c_str() : "Grade compile failed");
                if (submitted.diagnostics) for (const auto& diagnostic : compiled.diagnostics) submitted.diagnostics->push_back(diagnostic.message);
                if (!compiled.neutral()) {
                    impl_->checkCancellation();
                    working = graph.effects(working,compiled.document);
                }
            }
            const auto& metadata = selection.observedMetadata;
            const auto* formatName = av_get_pix_fmt_name(metadata.format);
            const auto repr = colorReprFromAvFrame(av);
            std::ostringstream path;
            const auto sourceId = !request.sourceId.empty() ? request.sourceId
                : clip ? (!clip->mediaRef.empty() ? clip->mediaRef : clip->sourcePath) : "<anonymous>";
            path << "source='" << sourceId << "' size=" << av->width << 'x' << av->height
                 << " pri=" << int(metadata.colorPrimaries) << " trc=" << int(metadata.colorTransfer)
                 << " matrix=" << int(metadata.colorSpace) << " range=" << int(metadata.colorRange)
                 << " format=" << int(metadata.format) << '(' << (formatName ? formatName : "unknown") << ')'
                 << " chroma=" << int(metadata.chromaLocation);
            if (av->format == AV_PIX_FMT_D3D11) {
                D3D11_TEXTURE2D_DESC native{};
                reinterpret_cast<ID3D11Texture2D*>(av->data[0])->GetDesc(&native);
                path << " dxgiFormat=" << int(native.Format);
            }
            if (hostTransfer) path << " delivery=D3D11VA-host-Vulkan";
            path << " effectiveRange=" << (repr.levels == PL_COLOR_LEVELS_FULL ? "full" : "limited");
            if (metadata.colorRange == AVCOL_RANGE_UNSPECIFIED)
                path << (repr.levels == PL_COLOR_LEVELS_FULL ? " (unspecified; RGB adapter uses full)"
                                                           : " (unspecified; adapter fallback limited)");
            path << " effectiveMatrix=" << int(repr.sys) << " interpretedInput='" << selection.colorSpace
                 << "' selectionOrigin=" << (selection.source == color::InputSelectionSource::Override ? "override"
                     : selection.source == color::InputSelectionSource::Metadata ? "metadata" : "fallback")
                 << " policy=" << inputPolicyVersion << " working='" << color::kWorkingSpace << "'";
            if (!inputPath.empty()) inputPath += " | ";
            inputPath += path.str();
            finishedRec709 &= inputPolicyVersion == 2 && selection.colorSpace == color::kExportDisplay;
            return working;
        };
        for (auto it = contributions.rbegin(); it != contributions.rend(); ++it) {
            impl_->checkCancellation();
            const auto* av = it->layer.frame->get();
            const double sar = av->sample_aspect_ratio.num > 0 && av->sample_aspect_ratio.den > 0
                ? av_q2d(av->sample_aspect_ratio) : 1.0;
            const auto* clip = !request.sourceMode && it->clip ? &it->clip->visualSnapshot : nullptr;
            const double rounding = clip ? clip->edgeRounding : 0;
            const double softness = clip ? clip->edgeSoftness : 0;
            const auto& t = it->appearance.transform;
            const auto& crop = it->appearance.crop;
            const double w = av->width, h = av->height;
            const auto geometry = layerGeometry(t,canvas.width,canvas.height,w,h,sar);
            if (!geometry.visible) continue;
            auto layer = prepare(*it);
            const bool affine = t != Transform{} || crop != Crop{} || rounding || softness ||
                w != canvas.width || h != canvas.height || sar != 1.0;
            if (affine) {
                const double halfW = w*(1-crop.left-crop.right)*0.5;
                const double halfH = h*(1-crop.top-crop.bottom)*0.5;
                const double edge = std::min(halfW,halfH);
                ops::LayerMask mask{{float(w*crop.left+halfW),float(h*crop.top+halfH),float(halfW),float(halfH)},
                                    float(rounding*edge),float(softness*edge)};
                layer = ops::prepareLayer(graph.expansion(), layer, graph.spec(layer), mask,
                    uint32_t(std::clamp(std::ceil(geometry.width),1.0,w)),
                    uint32_t(std::clamp(std::ceil(geometry.height),1.0,h)));
            }
            result = ops::compositeLayer(graph.expansion(), result, layer, target,
                {geometry.sourceX,geometry.sourceY,float(it->layer.opacity),int32_t(it->mode),affine,affine});
        }
        impl_->runtime.time = {request.targetFrame,timeBase.num,timeBase.den,request.targetFrame,
                               double(request.targetFrame)*timeBase.num/timeBase.den};
        std::map<VkImage,Image> imported;
        for (const auto& [key,frame] : impl_->auxiliary) {
            const auto ref = FrameAccess::image(frame);
            auto [it, fresh] = imported.try_emplace(ref.image);
            if (fresh) {
                rhi::TextureDescriptor desc{{ref.extent.width,ref.extent.height,1},ref.contract.format,
                                            rhi::Usage::Sampled | rhi::Usage::Storage};
                it->second = graph.input(rhi::borrowSynchronous(ref,desc,false),{"ACEScg",rg::AlphaMode::Straight});
            }
            graph.setExternalInput(key.first,key.second,it->second);
        }
        result = graph.effects(result,impl_->graphDocument,[&](const auto& from, const auto& to) {
            return impl_->colorPipeline->processor(from,to).gpuProgramSnapshot();
        },&impl_->runtime);
        impl_->checkCancellation();
        ColorOutputRequest resolved;
        auto contract = kWorkingImageContract;
        if (output) {
            result = impl_->appendOutput(graph,result,*output,finishedRec709,resolved);
            contract.primaries = effects::ColorPrimaries::unknown;
            contract.transfer = effects::ColorTransfer::unknown;
        }
        const auto extent = graph.spec(result).texture.size;
        auto composite = impl_->allocate({extent.width,extent.height},contract,request.targetFrame,timeBase);
        graph.renderTo(result,rhi::borrowDestination(FrameAccess::image(composite),graph.outputSpec(result).texture),impl_->cancelled);
        composite.complete();
        std::erase_if(impl_->interops,[&](const auto& entry) { return !activeInterops.contains(entry.first); });
        impl_->checkCancellation();
        composite.metadata().inputPath = std::move(inputPath);
        composite.metadata().finishedRec709 = finishedRec709;
        if (output) {
            composite.metadata().encoded = true;
            composite.metadata().outputSelection = std::move(resolved);
            impl_->reportColorPath(composite.metadata().inputPath,composite.metadata().outputSelection);
        }
        return composite;
    } catch (const std::exception& e) { if (error) *error = e.what(); return {}; }
}

RenderedFrame RenderEngine::output(const RenderedFrame& input, const ColorOutputRequest& request, std::string* error) {
    try {
        impl_->check(); impl_->checkCancellation(); require(input && !input.encoded() && FrameAccess::image(input).contract == kWorkingImageContract, "Output requires ACEScg image");
        auto contract = kWorkingImageContract; contract.primaries = effects::ColorPrimaries::unknown; contract.transfer = effects::ColorTransfer::unknown;
        auto frame = impl_->allocate(FrameAccess::image(input).extent,contract,input.position(),input.metadata().timeBase);
        ColorOutputRequest resolved;
        FrameGraph graph(*impl_->session);
        auto extent = FrameAccess::image(input).extent;
        auto source = graph.input(rhi::borrowImage(FrameAccess::image(input),
            {{extent.width,extent.height,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},[](auto) {}),
            {color::kWorkingSpace,rg::AlphaMode::Straight});
        auto result = impl_->appendOutput(graph,source,request,input.metadata().finishedRec709,resolved);
        graph.renderTo(result,rhi::borrowDestination(FrameAccess::image(frame),graph.spec(result).texture),impl_->cancelled);
        frame.complete();
        impl_->checkCancellation();
        frame.metadata().encoded = true;
        frame.metadata().outputSelection = std::move(resolved);
        frame.metadata().inputPath = input.metadata().inputPath;
        impl_->reportColorPath(frame.metadata().inputPath,frame.metadata().outputSelection);
        return frame;
    } catch (const std::exception& e) { if (error) *error = e.what(); return {}; }
}

std::shared_ptr<AVFrame> RenderEngine::download(
    const RenderedFrame& input, DownloadFormat format, std::string* error) {
    VkBuffer buffer = VK_NULL_HANDLE;

    try {
        impl_->check();
        impl_->checkCancellation();
        require(static_cast<bool>(input), "Download needs owned frame");
        impl_->waitGpu(FrameAccess::image(input).ready);
        impl_->checkCancellation();

        const auto image = FrameAccess::image(input);
        const VkDeviceSize bytes =
            static_cast<VkDeviceSize>(image.extent.width) * image.extent.height * 8;

        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = bytes;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        auto owner = VulkanContext::shared();
        auto& allocator = owner->allocator();
        auto allocation = allocator.buffer(bi,buffer,true,true,1,false);

        impl_->commands([&](VkCommandBuffer cmd) {
            Impl::barrier(cmd, image, image.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {image.extent.width, image.extent.height, 1};
            vkCmdCopyImageToBuffer(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   buffer, 1, &region);

            Impl::barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.layout);
        });

        AVFrame* raw = av_frame_alloc();
        require(raw != nullptr, "Cannot allocate download frame");
        auto frame = std::shared_ptr<AVFrame>(raw, [](AVFrame* p) {
            av_frame_free(&p);
        });

        raw->width = image.extent.width;
        raw->height = image.extent.height;
        raw->format = format == DownloadFormat::RgbaFloat ? AV_PIX_FMT_RGBAF32 : AV_PIX_FMT_RGBA64;
        raw->pts = input.position();
        raw->duration = 1;
        raw->time_base = input.metadata().timeBase;
        raw->sample_aspect_ratio = {1, 1};
        raw->color_range = AVCOL_RANGE_JPEG;
        raw->colorspace = AVCOL_SPC_RGB;
        raw->color_primaries = AVCOL_PRI_UNSPECIFIED;
        raw->color_trc = input.encoded() ? AVCOL_TRC_UNSPECIFIED : AVCOL_TRC_LINEAR;
        require(allocatePooledFrame(*raw,"render download"), "Cannot allocate download pixels");

        auto* mapped = allocator.mappedRead(allocation,bytes);
        const auto* halves = static_cast<const uint16_t*>(mapped);

        for (uint32_t y = 0; y < image.extent.height; ++y) {
            for (uint32_t x = 0; x < image.extent.width * 4; ++x) {
                const float value = halfToFloat(
                    halves[static_cast<size_t>(y) * image.extent.width * 4 + x]);

                if (format == DownloadFormat::RgbaFloat) {
                    reinterpret_cast<float*>(raw->data[0] + y * raw->linesize[0])[x] = value;
                } else {
                    reinterpret_cast<uint16_t*>(raw->data[0] + y * raw->linesize[0])[x] =
                        static_cast<uint16_t>(std::lround(
                            std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, 1.0f) * 65535.0f));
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

bool RenderEngine::setEffectGraphSnapshot(
    const EffectGraph& document, std::string* error) {
    try {
        impl_->check();
        if (!document.nodes().empty() && !document.validate(error)) return false;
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
    return impl_->graphDocument.setEnabled(id,value);
}

bool RenderEngine::setNodeVisible(uint64_t id, bool value) {
    impl_->check();
    return impl_->graphDocument.setVisible(id,value);
}

bool RenderEngine::setExternalInput(uint64_t id, uint32_t index, RenderedFrame frame) {
    impl_->check();
    auto node = impl_->graphDocument.node(id);
    if (!node || !node->extension || index >= node->extension->extras.size()) return false;
    if (!frame) {
        impl_->auxiliary.erase({id,index});
        return true;
    }
    auto& d = *node->extension;
    auto ref = FrameAccess::image(frame);
    if (frame.encoded() || ref.contract != kWorkingImageContract ||
        (d.width && d.width != ref.extent.width) || (d.height && d.height != ref.extent.height)) return false;
    impl_->auxiliary[{id,index}] = std::move(frame);
    return true;
}

bool RenderEngine::setNodeParameter(uint64_t id, const std::string& name, float value) {
    impl_->check();
    const auto* node = impl_->graphDocument.node(id);
    if (!node || !std::isfinite(value)) return false;
    auto it = node->parameter.find(name);
    if (it != node->parameter.end() && std::holds_alternative<bool>(it->second)) {
        if (value != 0 && value != 1) return false;
        return impl_->graphDocument.updateParameter(id,{{name,value != 0}});
    }
    if (it != node->parameter.end() && std::holds_alternative<int32_t>(it->second)) {
        if (double(value) < INT32_MIN || double(value) > INT32_MAX || value != std::floor(value)) return false;
        return impl_->graphDocument.updateParameter(id,{{name,int32_t(value)}});
    }
    return impl_->graphDocument.updateParameter(id,{{name,value}});
}

} // namespace heisenberg::renderer
