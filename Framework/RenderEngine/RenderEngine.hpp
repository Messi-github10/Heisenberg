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
namespace effects {
class EffectGraph;
}
namespace renderer {

struct EffectRuntime;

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
    // Injected contexts use the shared platform device and graphics queue.
    // The caller owns them and must keep them alive through shutdown.
    bool initialize(pl_gpu gpu, pl_vulkan vulkan,
                    ID3D11Device* device = nullptr,
                    ID3D11DeviceContext* context = nullptr,
                    std::string* error = nullptr);
    void shutdown();
    // Surface lifetime is independent of the offscreen renderer.
    bool attachSurface(void* nativeSurface, int width, int height, std::string* error = nullptr);
    void prepareColorWheels(const std::function<void(std::function<void()>)>& postToRenderThread);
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
    // Compose directly into the requested output space in one graph submission.
    RenderedFrame renderOutput(const RenderRequest&, const ColorOutputRequest&,
                               std::string* error = nullptr);
    RenderedFrame output(const RenderedFrame&, const ColorOutputRequest& = {},
                         std::string* error = nullptr);
    std::shared_ptr<AVFrame> download(const RenderedFrame&, DownloadFormat,
                                    std::string* error = nullptr);
    bool setEffectGraphSnapshot(const effects::EffectGraph&,
                                std::string* error = nullptr);
    effects::EffectGraph effectGraphSnapshot() const;
    EffectRuntime& effectRuntime();
    bool setNodeEnabled(uint64_t nodeId, bool enabled);
    bool setNodeVisible(uint64_t nodeId, bool visible);
    // Passing an empty frame removes the binding (restoring any default LUT).
    bool setExternalInput(uint64_t nodeId, uint32_t index, RenderedFrame image);
    bool setLutImage(uint64_t nodeId, RenderedFrame image) { return setExternalInput(nodeId,0,std::move(image)); }
    bool setNodeParameter(uint64_t nodeId, const std::string& name, float value);

private:
    RenderedFrame renderFrame(const RenderRequest&, const ColorOutputRequest*, std::string*);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace renderer
} // namespace heisenberg
