#pragma once

#include "RenderRequest.hpp"
#include "RenderedFrame.hpp"
#include <functional>
#include <memory>
#include <string>

extern "C" {
#include <libplacebo/gpu.h>
#include <libplacebo/vulkan.h>
}

struct ID3D11Device;
struct ID3D11DeviceContext;
namespace heisenberg {
struct CompositionPlan;
namespace filtergraph {
class VulkanGraphDocument;
}
namespace renderer {

enum class DownloadFormat {
    RgbaFloat,
    Rgba64
};

class RenderEngine {
public:
    RenderEngine();
    ~RenderEngine();
    RenderEngine(const RenderEngine&) = delete;
    RenderEngine& operator=(const RenderEngine&) = delete;
    // Initialize, render and shut down on the same worker. The default path
    // owns a per-engine GPU context on the shared platform device.
    bool initialize(std::string* error = nullptr);
    // Injected contexts remain owned by the caller and must outlive shutdown.
    bool initialize(pl_gpu gpu, pl_vulkan vulkan,
                    ID3D11Device* device = nullptr,
                    ID3D11DeviceContext* context = nullptr,
                    std::string* error = nullptr);
    void shutdown();
    // Surface lifetime is independent of the offscreen renderer.
    bool attachSurface(void* nativeSurface, int width, int height, std::string* error = nullptr);
    void detachSurface();
    bool hasSurface() const;
    void resize(int width, int height);
    bool present(const RenderedFrame& frame);

    void setCancellation(std::function<bool()> cancelled);
    RenderedFrame render(const RenderRequest&, std::string* error = nullptr);
    RenderedFrame render(const CompositionPlan&, int64_t targetFrame,
                         const std::vector<CompositionVideoLayer>& layers,
                         std::string* error = nullptr);
    RenderedFrame render(const CompositionPlan&, int64_t targetFrame,
                         const std::shared_ptr<VideoFrame>& source,
                         std::string* error = nullptr);
    RenderedFrame output(const RenderedFrame&, const ColorOutputRequest& = {},
                         std::string* error = nullptr);
    std::shared_ptr<AVFrame> download(const RenderedFrame&, DownloadFormat,
                                    std::string* error = nullptr);
    bool setFilterGraphSnapshot(const filtergraph::VulkanGraphDocument&,
                                std::string* error = nullptr);
    filtergraph::VulkanGraphDocument filterGraphSnapshot() const;
    bool setNodeParameter(uint64_t nodeId, const std::string& name, float value);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace renderer
} // namespace heisenberg
