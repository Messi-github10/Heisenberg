#include "VideoOutput.hpp"
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include "VideoPresenter.hpp"
#include "SwapChain.hpp"

#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <RenderEngine/Interop/FrameAccess.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>

#include <stdexcept>
#include <thread>

namespace heisenberg::output {
struct VideoOutput::Surface {
    const std::thread::id owner = std::this_thread::get_id();
    resource::DeviceLease lease;
    std::shared_ptr<renderer::PlaceboGpuContext> context;
    std::unique_ptr<renderer::PlaceboRenderer> blitter;
    // Drain presenter work and destroy the swapchain before returning the device.
    VideoPresenter presenter;

    void checkThread() const {
        if (owner != std::this_thread::get_id()) {
            throw std::logic_error("Video output requires its owning render worker");
        }
    }
};

VideoOutput::VideoOutput() = default;
VideoOutput::~VideoOutput() = default;

bool VideoOutput::attachSurface(
    void* window,
    int width,
    int height,
    resource::DeviceKey device,
    std::string* error
) {
    try {
        if (!window) {
            throw std::invalid_argument("Missing native window");
        }
        if (width <= 0 || height <= 0) {
            throw std::invalid_argument("Invalid output size");
        }
        detachSurface();
        auto lease = resource::applicationResources().videoDevice(resource::Api::Vulkan);
        if (!lease) {
            throw std::runtime_error("Video output device unavailable: " + lease.detail);
        }
        if (lease.value.key() != device) {
            throw std::runtime_error("Render device generation changed");
        }
        auto next = std::make_unique<Surface>();
        next->lease = std::move(lease.value);
        next->context = resource::borrowPlaceboGpu(next->lease);
        auto vk = next->context->plVulkan();
        auto gpu = next->context->plGpu();
        auto chain = std::make_unique<SwapChain>();
        const auto device = next->lease.context<renderer::VulkanContext>();
        if (!chain->initialize(
                vk, vk->instance, window, width, height, device && device->extendedColorEnabled()
            )) {
            throw std::runtime_error("SwapChain initialization failed");
        }
        next->blitter = std::make_unique<renderer::PlaceboRenderer>(gpu);
        if (!next->presenter.initialize(gpu, vk, std::move(chain), width, height)) {
            throw std::runtime_error("VideoPresenter initialization failed");
        }
        surface_ = std::move(next);
        return true;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return false;
    }
}

void VideoOutput::detachSurface() {
    if (surface_) {
        surface_->checkThread();
    }
    surface_.reset();
}

bool VideoOutput::hasSurface() const {
    return surface_ && surface_->lease;
}

void VideoOutput::resize(int width, int height) {
    if (!hasSurface()) {
        return;
    }
    surface_->checkThread();
    surface_->presenter.resize(width, height);
}

bool VideoOutput::refreshMonitor(MonitorMode mode) {
    if (!hasSurface()) {
        return false;
    }
    surface_->checkThread();
    return surface_->presenter.refreshMonitor(mode);
}

std::string VideoOutput::monitorStatus() const {
    return hasSurface() ? surface_->presenter.monitorStatus() : std::string{};
}

bool VideoOutput::present(const renderer::RenderedFrame& frame) {
    if (!hasSurface() || !frame) {
        return false;
    }
    surface_->checkThread();
    if (renderer::FrameAccess::deviceContext(frame).device != surface_->context->plVulkan()->device) {
        return false;
    }
    return surface_->presenter.presentFrame(frame, *surface_->blitter);
}
} // namespace heisenberg::output
