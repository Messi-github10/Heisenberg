#pragma once

#include <Common/NonCopy.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>
#include <vulkan/vulkan.h>
#include <memory>

struct AVFrame;
struct ID3D11Device;
struct ID3D11DeviceContext;

namespace heisenberg::renderer {

class D3D11VulkanInterop final : public NonCopy {
public:
    D3D11VulkanInterop();
    ~D3D11VulkanInterop();

    bool init(ID3D11Device* device, ID3D11DeviceContext* context,
              VkDevice vkDevice, VkPhysicalDevice vkPhysicalDevice,
              VkQueue graphicsQueue, uint32_t graphicsQueueFamily,
              int width, int height);
    void shutdown();

    bool processFrame(const AVFrame* hwFrame,
                      vulkan::VulkanImageRef& out);
    bool processRgbFrame(const AVFrame* hwFrame,
                         vulkan::VulkanImageRef& out);
    static constexpr size_t poolSize = 6;
    void releaseFrame(const vulkan::VulkanImageRef& borrowed, const vulkan::VulkanSyncPoint& done);
    bool resize(int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer
