#pragma once

#include <RenderEngine/RenderHardwareInterface/DriverApi/ExternalImage.hpp>
#include <RenderEngine/Interop/FrameAccess.hpp>
#include <Resources/Device/DeviceManager.hpp>

#include <libplacebo/gpu.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct AVFrame;

namespace heisenberg::renderer {
class PlaceboRenderer;

class TextureInput {
  public:
    TextureInput(pl_gpu, PlaceboRenderer&, vulkan::VulkanImageContext, ID3D11Device*, ID3D11DeviceContext*);
    ~TextureInput();
    void beginFrame();

    struct Input {
        RenderHardwareInterface::ExternalImage image;
        std::shared_ptr<AVFrame> host;
        int dxgiFormat{};
    };

    Input toVulkan(
        const AVFrame*,
        const resource::DeviceLease&,
        int64_t position,
        AVRational,
        VkExtent2D preview = {}
    );
    void finishFrame();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::renderer
