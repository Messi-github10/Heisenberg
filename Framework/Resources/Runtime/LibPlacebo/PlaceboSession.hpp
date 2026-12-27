#pragma once

#include <Resources/Device/DeviceManager.hpp>

#include <memory>
extern "C" {
#include <libplacebo/renderer.h>
}
struct ID3D11Device;

namespace heisenberg::renderer {
class PlaceboGpuContext;
}

namespace heisenberg::resource {
std::shared_ptr<renderer::PlaceboGpuContext> borrowPlaceboGpu(const DeviceLease&);

struct RendererDeleter {
    void operator()(pl_renderer) const;
};

using RendererLease = std::unique_ptr<std::remove_pointer_t<pl_renderer>, RendererDeleter>;
RendererLease borrowRenderer(pl_gpu, pl_log = nullptr);

// Renderer state is session-local. Compatible devices share compiled shader objects.
class PlaceboVideoSession {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    PlaceboVideoSession();
    ~PlaceboVideoSession();
    bool acquire(ID3D11Device*, bool withRenderer);
    void reset();
    pl_gpu gpu() const;
    pl_renderer renderer() const;
};
} // namespace heisenberg::resource
