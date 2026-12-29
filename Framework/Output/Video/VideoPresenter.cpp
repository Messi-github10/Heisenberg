#include <RenderEngine/Interop/FrameAccess.hpp>

#include "VideoPresenter.hpp"
#include <RenderEngine/ColorManagement/Output/OutputTarget.hpp>
#include "SwapChain.hpp"
#include <RenderEngine/Backend/LibPlacebo/PlaceboHDR.hpp>

#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <Resources/ResourceSystem.hpp>

#include <Utiles/Logger/Logger.hpp>
#include <volk.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace heisenberg::output {
using renderer::ColorOutputRequest;
using renderer::FrameAccess;
using renderer::PlaceboRenderer;
using renderer::RenderedFrame;

namespace {
using Clock = std::chrono::steady_clock;

uint64_t elapsedNanoseconds(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

bool fail(std::string* error, const char* message) {
    if (error) {
        *error = message;
    }
    LOG_ERROR("VideoPresenter: {}", message);
    return false;
}

bool outputColorSpace(const ColorOutputRequest& selection, pl_color_space& color) {
    // These are resolved OCIO output names, not the input/working-space tags.
    // A view may tone-map, but the display still determines its final encoding.
    if (selection.video.enabled && selection.colorSpace == "Linear Rec.2020") {
        color = renderer::normalizedVideo();
        return true;
    }
    const auto& space = selection.colorSpace.empty() ? selection.display : selection.colorSpace;
    color = pl_color_space_srgb;
    if (space == "sRGB - Display" || space == "sRGB Encoded Rec.709 (sRGB)") {
        return true;
    }
    if (space == "Rec.1886 Rec.709 - Display") {
        // The fixed studio config's Rec.1886 display is a pure 2.4 encoding.
        if (!renderer::color::preservesPreviewCodes(selection)) {
            color.transfer = PL_COLOR_TRC_GAMMA24;
        }
        // The explicit video-preview intent presents these SDR code values
        // unchanged, matching unmanaged SDR playback on the sRGB surface.
        return true;
    }
    return false;
}

bool supportedTarget(
    pl_gpu gpu,
    const pl_swapchain_frame& target,
    VkFormat& format,
    MonitorPath path = MonitorPath::Sdr
) {
    if (!target.fbo || !target.fbo->params.renderable) {
        return false;
    }
    if (!pl_vulkan_unwrap(gpu, target.fbo, &format, nullptr)) {
        return false;
    }
    // Inspect the actual VkImage format, not pl_fmt.name. libplacebo 365 has no
    // implicit-sRGB pl_fmt contract. Reject *_SRGB rather than sending encoded
    // values to an implicit linear-write attachment (which would double encode).
    const auto& repr = target.color_repr;
    const auto& space = target.color_space;
    const bool eightBit = format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool tenBit =
        format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    const int depth = eightBit ? 8 : tenBit ? 10 : 16;
    // Unspecified bit counts can be derived from the VkImage. Explicit
    // descriptions must agree with the storage for every presentation path.
    if (repr.sys != PL_COLOR_SYSTEM_RGB || repr.levels != PL_COLOR_LEVELS_FULL || repr.dovi ||
        repr.bits.bit_shift || (repr.bits.sample_depth && repr.bits.sample_depth != depth) ||
        (repr.bits.color_depth && repr.bits.color_depth != depth)) {
        return false;
    }
    switch (path) {
    case MonitorPath::ScRgb:
        return format == VK_FORMAT_R16G16B16A16_SFLOAT && space.primaries == PL_COLOR_PRIM_BT_709 &&
               space.transfer == PL_COLOR_TRC_SCRGB;
    case MonitorPath::Pq:
        return tenBit && space.primaries == PL_COLOR_PRIM_BT_2020 && space.transfer == PL_COLOR_TRC_PQ;
    case MonitorPath::Sdr:
        return (eightBit || tenBit) && space.primaries == PL_COLOR_PRIM_BT_709 &&
               space.transfer == PL_COLOR_TRC_SRGB && !pl_color_space_is_hdr(&space);
    default:
        return false;
    }
}

pl_frame rgbFrame(pl_tex texture, const pl_color_space& color) {
    pl_frame frame{};
    frame.num_planes = 1;
    frame.planes[0].texture = texture;
    frame.planes[0].components = 4;
    for (int i = 0; i < 4; ++i) {
        frame.planes[0].component_mapping[i] = i;
    }
    frame.repr = pl_color_repr_rgb;
    frame.repr.alpha = PL_ALPHA_INDEPENDENT;
    frame.color = color;
    frame.crop = {0, 0, static_cast<float>(texture->params.w), static_cast<float>(texture->params.h)};
    return frame;
}
} // namespace

bool blitPresentationFrame(
    pl_gpu gpu,
    PlaceboRenderer& blitter,
    pl_tex texture,
    const ColorOutputRequest& selection,
    const pl_swapchain_frame& surface,
    std::string* error
) {
    if (error) {
        error->clear();
    }
    if (!gpu || !texture || !texture->params.sampleable || texture->params.w <= 0 || texture->params.h <= 0) {
        return fail(error, "invalid presentation source");
    }
    pl_color_space sourceColor{};
    if (!outputColorSpace(selection, sourceColor)) {
        return fail(
            error,
            "unsupported/unknown encoded output selection; expected resolved sRGB or Rec.1886 Rec.709 output"
        );
    }
    VkFormat format = VK_FORMAT_UNDEFINED;
    MonitorPath path = MonitorPath::Sdr;
    if (selection.video.enabled) {
        if (surface.color_space.transfer == PL_COLOR_TRC_SCRGB) {
            path = MonitorPath::ScRgb;
        }
        if (surface.color_space.transfer == PL_COLOR_TRC_PQ) {
            path = MonitorPath::Pq;
        }
    }
    if (!supportedTarget(gpu, surface, format, path)) {
        return fail(
            error, "unsupported surface contract for the requested sRGB, scRGB or PQ presentation path"
        );
    }

    auto source = rgbFrame(texture, sourceColor);
    pl_frame target{};
    // Includes surface repr, color, physical extent, component mapping and
    // plane orientation. Do not replace these with requested window dimensions.
    pl_frame_from_swapchain(&target, &surface);
    const float width = static_cast<float>(surface.fbo->params.w);
    const float height = static_cast<float>(surface.fbo->params.h);
    const float aspect = static_cast<float>(texture->params.w) / texture->params.h;
    target.crop = {0, 0, width, height};
    if (aspect > width / height) {
        const float h = width / aspect;
        target.crop.y0 = (height - h) * 0.5f;
        target.crop.y1 = target.crop.y0 + h;
    } else {
        const float w = height * aspect;
        target.crop.x0 = (width - w) * 0.5f;
        target.crop.x1 = target.crop.x0 + w;
    }
    if (selection.video.enabled) {
        return blitter.presentVideo(source, target, selection.video) ||
               fail(error, "video output mapping failed");
    }
    // Colorimetric Rec.1886 is adapted once to sRGB. Explicit SDR video preview
    // instead preserves code values; neither path reruns an ACES rendering view.
    if (!blitter.render(&source, &target, renderer::PlaceboPass::Present)) {
        return fail(error, "final presentation blit failed");
    }
    return true;
}

struct VideoPresenter::Impl {
    pl_gpu gpu = nullptr;
    pl_vulkan vulkan = nullptr;
    std::unique_ptr<SwapChain> swapChain;
    ResizeCallback onResize;
    PresentCallback onPresent;
    int width = 0, height = 0;
    VkSemaphore readDone = VK_NULL_HANDLE;
    uint64_t readValue = 0;
    SyncStats stats;
    bool loggedSurface = false;
    MonitorMode mode = MonitorMode::Auto;
    bool video = false, hdrProject = false;

    // A wrapper never owns the underlying VkImage. Keep its frame and ready
    // semaphore alive until libplacebo's final read and layout return complete.
    struct PendingRead {
        RenderedFrame frame;
        VkImage image{};
        uint64_t value{};
    };

    std::array<PendingRead, SwapChain::depth> reads{};
    size_t nextRead{};
    size_t pending{};
    bool deferReads{};

    void retire(uint64_t completed) {
        for (auto& read : reads) {
            if (read.value && read.value <= completed) {
                read = {};
                --pending;
            }
        }
    }

    bool collect(uint64_t required) {
        if (!pending) {
            return true;
        }
        uint64_t completed{};
        auto result = vkGetSemaphoreCounterValue(vulkan->device, readDone, &completed);
        if (result == VK_SUCCESS && completed < required) {
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 1;
            wait.pSemaphores = &readDone;
            wait.pValues = &required;
            const auto start = Clock::now();
            result = vkWaitSemaphores(vulkan->device, &wait, UINT64_MAX);
            ++stats.timelineWaits;
            stats.waitNanoseconds += elapsedNanoseconds(start);
            completed = required;
        }
        if (result != VK_SUCCESS) {
            if (result == VK_ERROR_DEVICE_LOST) {
                resource::applicationResources().reportVulkanLoss(result, "presentation read");
            }
            return fail(nullptr, "presentation read timeline failed");
        }
        retire(completed);
        return true;
    }

    bool prepare(VkImage image, pl_vulkan_sem& ready) {
        // Only overwriting a live slot requires a CPU wait.
        const auto required = reads[nextRead].value;
        if (required && !collect(required)) {
            return false;
        }
        // A paused frame can recur before its previous layout return. Chain
        // the next GPU read after the most recent one, which already waited
        // on the producer. The signaled value always precedes this frame's.
        uint64_t previous{};
        for (const auto& read : reads) {
            if (read.image == image) {
                previous = std::max(previous, read.value);
            }
        }
        if (previous) {
            ready = {readDone, previous};
        }
        return true;
    }
};

bool VideoPresenter::refreshMonitor(MonitorMode mode) {
    if (!impl_->swapChain) {
        impl_->mode = mode;
        return false;
    }
    const auto display = impl_->swapChain->probeDisplay();
    if (impl_->swapChain->matches(mode, impl_->video, impl_->hdrProject, display) ||
        !impl_->collect(impl_->readValue)) {
        return false;
    }
    impl_->mode = mode;
    const auto changed = impl_->swapChain->update(mode, impl_->video, impl_->hdrProject, &display);
    if (changed) {
        impl_->loggedSurface = false;
    }
    return changed;
}

std::string VideoPresenter::monitorStatus() const {
    return impl_->swapChain ? impl_->swapChain->status() : std::string{};
}

VideoPresenter::SyncStats VideoPresenter::syncStats() const {
    return impl_->stats;
}

VideoPresenter::VideoPresenter() : impl_(std::make_unique<Impl>()) {}

VideoPresenter::~VideoPresenter() {
    shutdown();
}

bool VideoPresenter::initialize(
    pl_gpu gpu,
    pl_vulkan vk,
    std::unique_ptr<SwapChain> swapChain,
    int width,
    int height
) {
    if (impl_->gpu || !gpu || !vk || vk->gpu != gpu || !swapChain || !swapChain->isValid()) {
        return false;
    }
    const auto& config = resource::applicationResources().config();
    // With a finite resource budget the producer may need this exact slot to
    // render the next frame before presentFrame is called again.
    impl_->deferReads = config.renderSlots == UINT64_MAX && config.gpuLimit == UINT64_MAX;
    impl_->stats = {};
    impl_->nextRead = 0;
    impl_->readValue = 0;
    impl_->gpu = gpu;
    impl_->vulkan = vk;
    impl_->swapChain = std::move(swapChain);
    impl_->width = width;
    impl_->height = height;
    impl_->loggedSurface = false;
    pl_vulkan_sem_params semaphore{};
    semaphore.type = VK_SEMAPHORE_TYPE_TIMELINE;
    impl_->readDone = pl_vulkan_sem_create(gpu, &semaphore);
    if (!impl_->readDone) {
        shutdown();
        return false;
    }
    return true;
}

void VideoPresenter::shutdown() {
    if (!impl_->gpu) {
        return;
    }
    pl_gpu_finish(impl_->gpu);
    impl_->retire(UINT64_MAX);
    impl_->swapChain.reset();
    if (impl_->readDone) {
        pl_vulkan_sem_destroy(impl_->gpu, &impl_->readDone);
    }
    impl_->gpu = nullptr;
    impl_->vulkan = nullptr;
}

void VideoPresenter::resize(int width, int height) {
    impl_->width = width;
    impl_->height = height;
    if (impl_->swapChain && width > 0 && height > 0) {
        refreshMonitor(impl_->mode);
        if (!impl_->swapChain->paused()) {
            impl_->swapChain->resize(&width, &height);
        }
    }
    if (impl_->onResize) {
        impl_->onResize(width, height);
    }
}

void VideoPresenter::setOnResize(ResizeCallback callback) {
    impl_->onResize = std::move(callback);
}

void VideoPresenter::setOnPresent(PresentCallback callback) {
    impl_->onPresent = std::move(callback);
}

bool VideoPresenter::presentFrame(const RenderedFrame& frame, PlaceboRenderer& blitter) {
    if (!impl_->gpu || !impl_->swapChain || !frame || !frame.outputReady() || impl_->width <= 0 ||
        impl_->height <= 0) {
        return false;
    }
    pl_color_space sourceColor{};
    if (!outputColorSpace(frame.outputSelectionMetadata(), sourceColor)) {
        return fail(nullptr, "unsupported/unknown RenderedFrame output encoding");
    }
    auto selection = frame.outputSelectionMetadata();
    if (impl_->video != selection.video.enabled || impl_->hdrProject != selection.video.hdrProject) {
        if (!impl_->collect(impl_->readValue)) {
            return false;
        }
        impl_->video = selection.video.enabled;
        impl_->hdrProject = selection.video.hdrProject;
    }
    impl_->swapChain->update(impl_->mode, impl_->video, impl_->hdrProject);
    if (impl_->swapChain->paused()) {
        return false;
    }
    if (impl_->swapChain->peak() > 0) {
        selection.video.peakNits = impl_->swapChain->peak();
    }
    const auto image = FrameAccess::image(frame);
    if (image.contract != frame.colorPlan().contract()) {
        return fail(nullptr, "Presentation input contract mismatch");
    }
    pl_vulkan_release_params release{};
    release.semaphore = {image.ready.semaphore, image.ready.value};
    if (!impl_->prepare(image.image, release.semaphore)) {
        return false;
    }
    pl_vulkan_wrap_params wp{};
    wp.image = image.image;
    wp.width = image.extent.width;
    wp.height = image.extent.height;
    wp.format = image.vkFormat;
    wp.usage = image.usage;
    auto sourceTexture = pl_vulkan_wrap(impl_->gpu, &wp);
    if (!sourceTexture) {
        return false;
    }
    release.tex = sourceTexture;
    release.layout = image.layout;
    release.qf = image.queueFamilyIndex;
    pl_vulkan_release_ex(impl_->gpu, &release);
    pl_swapchain_frame surface{};
    const auto acquireStart = Clock::now();
    bool acquired = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto& chain = *impl_->swapChain;
        const auto path = chain.path();
        if (chain.startFrame(impl_->width, impl_->height, surface)) {
            VkFormat actual{};
            if (supportedTarget(impl_->gpu, surface, actual, path)) {
                acquired = true;
                break;
            }
            // Every start_frame requires a matching submit. Never write
            // SDR values to an unknown surface, even on a transient switch.
            const float black[4]{0, 0, 0, 1};
            if (surface.fbo) {
                pl_tex_clear(impl_->gpu, surface.fbo, black);
            }
            if (!chain.submitFrame()) {
                chain.failedSubmission();
                break;
            }
            chain.swapBuffers();
        }
        chain.rejectSurface();
        if (chain.paused()) {
            break;
        }
    }
    impl_->stats.acquireNanoseconds += elapsedNanoseconds(acquireStart);
    bool success = acquired;
    if (acquired) {
        if (!impl_->loggedSurface && surface.fbo) {
            VkFormat format = VK_FORMAT_UNDEFINED;
            pl_vulkan_unwrap(impl_->gpu, surface.fbo, &format, nullptr);
            const auto plFormat = surface.fbo->params.format;
            LOG_INFO(
                "VideoPresenter: actual surface VkFormat={} ({}) plformat={} extent={}x{} repr(sys={},levels={},alpha={},sample_depth={},color_depth={},shift={}) primaries={} transfer={} flipped={}",
                static_cast<int>(format), vk::to_string(static_cast<vk::Format>(format)),
                plFormat ? plFormat->name : "unknown", surface.fbo->params.w, surface.fbo->params.h,
                static_cast<int>(surface.color_repr.sys), static_cast<int>(surface.color_repr.levels),
                static_cast<int>(surface.color_repr.alpha), surface.color_repr.bits.sample_depth,
                surface.color_repr.bits.color_depth, surface.color_repr.bits.bit_shift,
                pl_color_primaries_name(surface.color_space.primaries),
                pl_color_transfer_name(surface.color_space.transfer), surface.flipped
            );
            impl_->loggedSurface = true;
        }
        using renderer::color::SurfaceEncoding;
        const auto path = impl_->swapChain->path();
        try {
            const auto branch = frame.colorPlan().adapt(
                path == MonitorPath::ScRgb ? SurfaceEncoding::ScRgb
                : path == MonitorPath::Pq  ? SurfaceEncoding::Pq
                                           : SurfaceEncoding::Sdr,
                false
            );
            using renderer::color::Transform;
            const auto presentation = renderer::color::preservesPreviewCodes(selection)
                                          ? Transform::PresentCodes
                                          : Transform::Present;
            success = branch.back().transform == presentation &&
                      blitPresentationFrame(impl_->gpu, blitter, sourceTexture, selection, surface);
        } catch (const std::exception& error) {
            success = fail(nullptr, error.what());
        }
        if (!success && surface.fbo) {
            // There is no swapchain cancel API. Consume the acquired frame in
            // lockstep, but never expose unknown/incorrect encoded image data.
            const float black[4] = {0, 0, 0, 1};
            pl_tex_clear(impl_->gpu, surface.fbo, black);
        }
    }
    pl_vulkan_hold_params hold{};
    hold.tex = sourceTexture;
    hold.layout = image.layout;
    hold.qf = image.queueFamilyIndex;
    hold.semaphore.sem = impl_->readDone;
    hold.semaphore.value = ++impl_->readValue;
    const bool returned = pl_vulkan_hold_ex(impl_->gpu, &hold);
    if (returned) {
        pl_gpu_flush(impl_->gpu);
        // The hold has returned the wrapper to us. Drop it now so another
        // consumer can wrap this image. Only its backing storage must survive.
        pl_tex_destroy(impl_->gpu, &sourceTexture);
        impl_->reads[impl_->nextRead] = {frame, image.image, impl_->readValue};
        impl_->nextRead = (impl_->nextRead + 1) % impl_->reads.size();
        impl_->stats.peakPending = std::max(impl_->stats.peakPending, ++impl_->pending);
    } else {
        // A failed hold will never signal readDone. Drain before dropping the lease.
        const auto start = Clock::now();
        pl_gpu_finish(impl_->gpu);
        ++impl_->stats.fullDrains;
        impl_->stats.waitNanoseconds += elapsedNanoseconds(start);
        pl_tex_destroy(impl_->gpu, &sourceTexture);
        impl_->retire(UINT64_MAX);
    }
    // Even failure must unlock an acquired swapchain frame.
    const auto submitStart = Clock::now();
    const bool submitted = acquired && impl_->swapChain->submitFrame();
    if (!success || !returned || !submitted) {
        if (acquired) {
            impl_->swapChain->failedSubmission();
        }
        if (returned) {
            impl_->collect(impl_->readValue);
        }
        return false;
    }
    impl_->swapChain->swapBuffers();
    impl_->swapChain->confirmSurface();
    impl_->stats.submitAndSwapNanoseconds += elapsedNanoseconds(submitStart);
    if (!impl_->collect(impl_->deferReads ? 0 : impl_->readValue)) {
        return false;
    }
    if (impl_->onPresent) {
        impl_->onPresent();
    }
    return true;
}
} // namespace heisenberg::output
