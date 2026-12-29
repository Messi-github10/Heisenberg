//
// Created by NiceFold on 2026/7/15.
//

#pragma once

#include <memory>
#include <chrono>
#include "Monitor.hpp"

#include <Common/NonCopy.hpp>

#include <vulkan/vulkan.hpp>

extern "C" {
#include <libplacebo/swapchain.h>
#include <libplacebo/vulkan.h>
}

namespace heisenberg {
namespace output {

class SwapChain : public NonCopy {
  public:
    static constexpr int depth = 3;
    SwapChain();
    ~SwapChain();

    SwapChain(SwapChain&&) = delete;
    SwapChain& operator=(SwapChain&&) = delete;

    bool initialize(
        pl_vulkan plVk,
        vk::Instance vkInst,
        void* hwnd,
        int width,
        int height,
        bool extendedColor = false
    );

    struct Probe {
        DisplayState display;
        SurfaceModes modes;
    };
    Probe probeDisplay() const;
    bool matches(MonitorMode, bool video, bool hdrProject, const Probe&) const;
    bool update(MonitorMode, bool video, bool hdrProject, const Probe* probe = nullptr);
    MonitorPath path() const { return selection_.candidate(); }
    float peak() const { return display_.peak; }
    bool paused() const { return selection_.paused(); }
    const std::string& status() const { return selection_.status(); }
    void confirmSurface();
    void failedSubmission();
    void rejectSurface();
    void shutdown();

    // Preserve the complete surface contract, including repr, colorspace and
    // orientation. A successful acquire must be paired with submitFrame().
    bool startFrame(int width, int height, pl_swapchain_frame& target);
    // Compatibility for callers which do not render color-managed content.
    pl_tex startFrame(int width, int height);

    bool submitFrame();
    void swapBuffers();
    bool resize(int* width, int* height);

    bool isValid() const {
        return sw_ != nullptr;
    }

  private:
    void* window_{};
    VkPhysicalDevice physical_{};
    DisplayState display_;
    MonitorMode mode_ = MonitorMode::Auto;
    bool extended_{}, video_{}, hdrProject_{}, initialized_{};
    MonitorSelection selection_;
    SurfaceModes modes_;
    std::chrono::steady_clock::time_point retryAt_{};
    unsigned failures_ = 0;
    pl_vulkan vulkan_ = nullptr;
    void applyHint();
    bool createChain();
    void scheduleRetry();
    pl_swapchain sw_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    vk::Instance instance_;
};

} // namespace output
} // namespace heisenberg
