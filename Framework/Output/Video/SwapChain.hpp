//
// Created by NiceFold on 2026/7/15.
//

#pragma once

#include <memory>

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

    bool initialize(pl_vulkan plVk, vk::Instance vkInst, void* hwnd, int width, int height);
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
    pl_swapchain sw_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    vk::Instance instance_;
};

} // namespace output
} // namespace heisenberg
