#include "PlaceboSession.hpp"
#include "PlaceboGpuContext.hpp"
#include "PlaceboLog.hpp"
#include "PlaceboShaderCache.hpp"

#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>

#include <d3d11.h>
extern "C" {
#include <libplacebo/d3d11.h>
}

namespace heisenberg::resource {
std::shared_ptr<renderer::PlaceboGpuContext> borrowPlaceboGpu(const DeviceLease& lease) {
    auto native = lease.context<renderer::VulkanContext>();
    if (!native) {
        throw std::runtime_error("Invalid render device lease");
    }
    renderer::VulkanResources resources{native->vkInstance(),    native->physicalDevice(),
                                        native->device(),        native->graphicsQueueFamily(),
                                        native->graphicsQueue(), native->getInstanceProcAddr()};
    resources.enabledFeatures = native->enabledDeviceFeatures();
    resources.enabledExtensions = native->enabledDeviceExtensions();

    struct Session {
        DeviceLease device;
        renderer::PlaceboGpuContext context;

        Session(DeviceLease lease, const renderer::VulkanResources& vk)
            : device(std::move(lease)), context(vk) {}
    };

    auto session = std::make_shared<Session>(lease, resources);
    return {session, &session->context};
}

RendererLease borrowRenderer(pl_gpu gpu, pl_log log) {
    return RendererLease(pl_renderer_create(log, gpu));
}

void RendererDeleter::operator()(pl_renderer handle) const {
    pl_renderer_destroy(&handle);
}

struct PlaceboVideoSession::Impl {
    std::shared_ptr<renderer::PlaceboShaderCache> cache;
    pl_log log = nullptr;
    pl_d3d11 d3d = nullptr;
    RendererLease renderer;

    ~Impl() {
        if (d3d) {
            std::lock_guard lock(heisenberg::renderer::D3D11Context::access(d3d->device));
            renderer.reset();
            pl_d3d11_destroy(&d3d);
        }
        if (log) {
            pl_log_destroy(&log);
        }
    }
};

PlaceboVideoSession::PlaceboVideoSession() = default;
PlaceboVideoSession::~PlaceboVideoSession() = default;

void PlaceboVideoSession::reset() {
    impl_.reset();
}

pl_gpu PlaceboVideoSession::gpu() const {
    return impl_ ? impl_->d3d->gpu : nullptr;
}

pl_renderer PlaceboVideoSession::renderer() const {
    return impl_ ? impl_->renderer.get() : nullptr;
}

bool PlaceboVideoSession::acquire(ID3D11Device* device, bool withRenderer) {
    if (!device) {
        return false;
    }
    auto session = std::make_unique<Impl>();
    session->log = heisenberg::renderer::createPlaceboLog();
    if (!session->log) {
        return false;
    }
    auto params = pl_d3d11_default_params;
    params.device = device;
    params.allow_software = false;
    session->cache = renderer::PlaceboShaderCache::forD3D11(device);
    std::lock_guard lock(heisenberg::renderer::D3D11Context::access(device));
    session->d3d = pl_d3d11_create(session->log, &params);
    if (!session->d3d || !session->d3d->gpu) {
        return false;
    }
    if (session->cache) {
        pl_gpu_set_cache(session->d3d->gpu, session->cache->get());
    }
    if (withRenderer) {
        session->renderer = borrowRenderer(session->d3d->gpu, session->log);
        if (!session->renderer) {
            return false;
        }
    }
    impl_ = std::move(session);
    return true;
}
} // namespace heisenberg::resource
