//
// Created by NiceFold on 2026/7/15.
//

#include "SwapChain.hpp"

#include <Utiles/Logger/Logger.hpp>
#include <volk.h>
#include <algorithm>
#include <vector>

namespace heisenberg {
namespace output {

SwapChain::SwapChain() = default;

SwapChain::~SwapChain() {
    shutdown();
}

bool SwapChain::initialize(
    pl_vulkan plVk,
    vk::Instance vkInst,
    void* hwnd,
    int width,
    int height,
    bool extendedColor
) {
    window_ = hwnd;
    physical_ = plVk->phys_device;
    extended_ = extendedColor;
    initialized_ = false;
    instance_ = vkInst;

    VkWin32SurfaceCreateInfoKHR surfaceInfo = {};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.hinstance = GetModuleHandle(nullptr);
    surfaceInfo.hwnd = reinterpret_cast<HWND>(hwnd);

    VkInstance rawInst = static_cast<VkInstance>(vkInst);
    PFN_vkCreateWin32SurfaceKHR fpCreateSurface = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
        vkGetInstanceProcAddr(rawInst, "vkCreateWin32SurfaceKHR")
    );
    if (!fpCreateSurface) {
        LOG_ERROR("SwapChain: vkCreateWin32SurfaceKHR not available");
        return false;
    }

    VkResult res = fpCreateSurface(rawInst, &surfaceInfo, nullptr, &surface_);
    if (res != VK_SUCCESS) {
        LOG_ERROR("SwapChain: vkCreateWin32SurfaceKHR failed (VkResult={})", static_cast<int>(res));
        return false;
    }

    vulkan_ = plVk;
    if (!createChain()) {
        LOG_ERROR("SwapChain: pl_vulkan_create_swapchain failed");
        shutdown();
        return false;
    }
    // libplacebo 365 has no disable_hdr creation option. This is a preference,
    // not a guarantee: Presenter must validate every acquired surface contract.
    pl_swapchain_colorspace_hint(sw_, &pl_color_space_srgb);

    int w = width, h = height;
    if (!resize(&w, &h)) {
        LOG_ERROR("SwapChain: initial SDR surface resize failed");
        shutdown();
        return false;
    }

    LOG_INFO("SwapChain: created — {}x{}", w, h);
    return true;
}

bool SwapChain::createChain() {
    if (sw_) {
        pl_swapchain_destroy(&sw_);
    }
    pl_vulkan_swapchain_params params{};
    params.surface = surface_;
    params.present_mode = VK_PRESENT_MODE_FIFO_KHR;
    params.swapchain_depth = depth;
    sw_ = pl_vulkan_create_swapchain(vulkan_, &params);
    return sw_ != nullptr;
}

SwapChain::Probe SwapChain::probeDisplay() const {
    Probe probe{displayState(window_), {extended_}};
    auto& modes = probe.modes;
    uint32_t count{};
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr) != VK_SUCCESS || !count) {
        return probe;
    }
    std::vector<VkSurfaceFormatKHR> formats(count);
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data()) != VK_SUCCESS) {
        return probe;
    }
    formats.resize(count);
    for (auto f : formats) {
        const bool ten =
            f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        modes.sdr |= (ten || f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM ||
                      f.format == VK_FORMAT_UNDEFINED) &&
                     f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        modes.scRgb |= f.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                       f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        modes.pq |= ten && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
    }
    return probe;
}

bool SwapChain::matches(MonitorMode mode, bool video, bool hdrProject, const Probe& probe) const {
    // System SDR desktop white is not the project's creative white.
    const auto& display = probe.display;
    return initialized_ && display.monitor == display_.monitor && display.active == display_.active &&
           display.supported == display_.supported && display.peak == display_.peak &&
           modes_ == probe.modes && mode == mode_ && video == video_ && hdrProject == hdrProject_ &&
           (!selection_.retryNeeded() || std::chrono::steady_clock::now() < retryAt_);
}

bool SwapChain::update(MonitorMode mode, bool video, bool hdrProject, const Probe* probe) {
    // During playback only the serialized monitor refresh (also run while
    // paused) re-probes the OS and retries. Avoid polling DXGI every frame.
    if (!probe && initialized_ && mode == mode_ && video == video_ && hdrProject == hdrProject_) {
        return false;
    }
    const auto next = probe ? *probe : probeDisplay();
    if (matches(mode, video, hdrProject, next)) {
        return false;
    }
    const bool recover = initialized_ && selection_.paused();
    if (mode != mode_ || display_.monitor != next.display.monitor || display_.active != next.display.active ||
        modes_ != next.modes) {
        failures_ = 0;
    }
    initialized_ = true;
    mode_ = mode;
    video_ = video;
    hdrProject_ = hdrProject;
    display_ = next.display;
    modes_ = next.modes;
    selection_.begin(mode, video, hdrProject, display_, modes_);
    if (paused()) {
        scheduleRetry();
    } else if ((recover || !sw_) && !createChain()) {
        selection_.suspend("swapchain recreation failed");
        scheduleRetry();
    } else {
        applyHint();
    }
    return true;
}

void SwapChain::applyHint() {
    if (paused() || !sw_) {
        return;
    }
    auto hint = pl_color_space_srgb;
    if (path() != MonitorPath::Sdr) {
        if (path() == MonitorPath::ScRgb) {
            hint.transfer = PL_COLOR_TRC_SCRGB;
        } else {
            hint = pl_color_space_hdr10;
        }
        hint.hdr.max_luma = display_.peak > 0 ? display_.peak : 1000;
    }
    pl_swapchain_colorspace_hint(sw_, &hint);
}

void SwapChain::scheduleRetry() {
    // A stopped chain gets a new chance on the next timer tick. Keep
    // displaying a verified fallback instead of flashing black every second.
    const auto seconds = paused() ? 1u : 2u << std::min(failures_, 4u);
    retryAt_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    if (failures_ < 5) {
        ++failures_;
    }
}

void SwapChain::rejectSurface() {
    selection_.reject();
    if (paused()) {
        scheduleRetry();
    } else {
        applyHint();
    }
}

void SwapChain::confirmSurface() {
    if (selection_.actual()) {
        return;
    }
    selection_.confirm();
    if (selection_.retryNeeded()) {
        scheduleRetry();
    } else {
        failures_ = 0;
    }
}

void SwapChain::failedSubmission() {
    selection_.suspend("swapchain submission failed");
    scheduleRetry();
}

void SwapChain::shutdown() {
    if (sw_) {
        pl_swapchain_destroy(&sw_);
    }
    if (surface_ && instance_) {
        vkDestroySurfaceKHR(static_cast<VkInstance>(instance_), surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
}

bool SwapChain::startFrame(int width, int height, pl_swapchain_frame& target) {
    target = {};
    if (!sw_ || paused() || width <= 0 || height <= 0) {
        return false;
    }

    int w = width, h = height;
    if (!pl_swapchain_resize(sw_, &w, &h)) {
        return false;
    }
    return pl_swapchain_start_frame(sw_, &target);
}

pl_tex SwapChain::startFrame(int width, int height) {
    pl_swapchain_frame target{};
    return startFrame(width, height, target) ? target.fbo : nullptr;
}

bool SwapChain::submitFrame() {
    if (!sw_) {
        return false;
    }
    return pl_swapchain_submit_frame(sw_);
}

void SwapChain::swapBuffers() {
    if (!sw_) {
        return;
    }
    pl_swapchain_swap_buffers(sw_);
}

bool SwapChain::resize(int* width, int* height) {
    if (!sw_) {
        return false;
    }
    if (!width || !height || *width <= 0 || *height <= 0) {
        return false;
    }
    return pl_swapchain_resize(sw_, width, height);
}

} // namespace output
} // namespace heisenberg
