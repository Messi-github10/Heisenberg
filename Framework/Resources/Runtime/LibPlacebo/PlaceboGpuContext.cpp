#include "PlaceboLog.hpp"
//
// Created by NiceFold on 2026/6/30.
//

#include "PlaceboGpuContext.hpp"
#include "PlaceboShaderCache.hpp"

#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>

#include <libplacebo/vulkan.h>
#include <volk.h>
#include <Utiles/Logger/Logger.hpp>

#include <stdexcept>
#include <cstring>

namespace heisenberg {
namespace renderer {

struct PlaceboGpuContext::Impl {
    std::shared_ptr<VulkanContext> owner = VulkanContext::shared();
    std::shared_ptr<PlaceboShaderCache> cache;
    pl_log pl_logger = nullptr;
    pl_vulkan pl_vk = nullptr;

    ~Impl() {
        if (pl_vk) {
            pl_vulkan_destroy(&pl_vk);
        }
        if (pl_logger) {
            pl_log_destroy(&pl_logger);
        }
    }
};

PlaceboGpuContext::PlaceboGpuContext(const VulkanResources& vkRes) : impl_(std::make_unique<Impl>()) {
    createLog();
    importVulkan(vkRes);
}

PlaceboGpuContext::~PlaceboGpuContext() = default;

void PlaceboGpuContext::createLog() {
    impl_->pl_logger = heisenberg::renderer::createPlaceboLog();
    if (!impl_->pl_logger) {
        throw std::runtime_error("pl_log_create() failed");
    }

    LOG_INFO("libplacebo: pl_log created");
}

void PlaceboGpuContext::importVulkan(const VulkanResources& vkRes) {
    auto enabledFeatures = vkRes.enabledFeatures;
    auto extensions = vkRes.enabledExtensions;
    if (!enabledFeatures) {
        auto nativeContext = VulkanContext::shared();
        auto& shared = *nativeContext;
        if (vkRes.device != shared.device()) {
            throw std::invalid_argument(
                "PlaceboGpuContext import needs the actual enabled Vulkan feature contract"
            );
        }
        enabledFeatures = shared.enabledDeviceFeatures();
        extensions = shared.enabledDeviceExtensions();
    }
    if (!enabledFeatures) {
        throw std::invalid_argument("PlaceboGpuContext cannot import an uninitialized Vulkan device");
    }

    struct pl_vulkan_import_params vp = {};
    vp.instance = vkRes.instance;
    vp.get_proc_addr = vkRes.getProcAddr;
    vp.phys_device = vkRes.physDevice;
    vp.device = vkRes.device;
    vp.extensions = extensions.data();
    vp.num_extensions = static_cast<int>(extensions.size());
    vp.features = enabledFeatures;
    vp.max_api_version = vkRes.apiVersion;
    vp.queue_graphics = {vkRes.graphicsQF, 1};
    vp.queue_compute = {0};
    vp.queue_transfer = {0};
    vp.queue_ctx = &queueAccess(vkRes.graphicsQueue);
    vp.lock_queue = lockVulkanQueue;
    vp.unlock_queue = unlockVulkanQueue;

    impl_->pl_vk = pl_vulkan_import(impl_->pl_logger, &vp);
    if (!impl_->pl_vk) {
        throw std::runtime_error("pl_vulkan_import() failed");
    }
    impl_->cache = PlaceboShaderCache::forVulkan(vkRes);
    if (impl_->cache) {
        pl_gpu_set_cache(impl_->pl_vk->gpu, impl_->cache->get());
    }

    LOG_INFO(
        "libplacebo: pl_vulkan imported from external device — maxTex2D={}",
        impl_->pl_vk->gpu->limits.max_tex_2d_dim
    );
}

pl_gpu PlaceboGpuContext::plGpu() const {
    return impl_->pl_vk->gpu;
}

pl_vulkan PlaceboGpuContext::plVulkan() const {
    return impl_->pl_vk;
}

} // namespace renderer
} // namespace heisenberg
