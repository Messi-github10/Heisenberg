#pragma once

#include "ColorConfiguration.hpp"
#include <Platform/Vulkan/VulkanImage.hpp>

namespace heisenberg::renderer::color {

struct ColorGpuCacheStats {
    uint64_t hits = 0, misses = 0, shaderCompilations = 0, lutUploads = 0, evictions = 0;
    size_t residentPrograms = 0;
};

// Synchronous GPU submissions retain no borrowed images: completion is waited
// before execute returns; ready is a persistent timeline semaphore. Caller owns
// output allocation/lease and must set its layout to SHADER_READ_ONLY_OPTIMAL.
// Device/context must outlive this object. This pass/pipeline must outlive
// downstream submissions using its returned semaphore. An owned-frame renderer
// may host-wait ready, then publish its own lease-owned completion semaphore.
class ColorGpuPass {
public:
    explicit ColorGpuPass(platform::VulkanImageContext context);
    ~ColorGpuPass();
    ColorGpuPass(const ColorGpuPass&) = delete;
    ColorGpuPass& operator=(const ColorGpuPass&) = delete;
    // Callback must be thread-safe. Setting it is serialized with execute;
    // request cancellation by changing the token observed by the callback.
    // A submitted pass is always drained before throwing "Cancelled".
    void setCancellation(std::function<bool()> cancellation);
    ColorGpuCacheStats cacheStats() const;
    platform::VulkanSyncPoint execute(const GpuProgram& program,
        const platform::VulkanImageRef& input,
        const platform::VulkanImageRef& output);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class ColorPipeline final : public ColorConfiguration {
public:
    explicit ColorPipeline(platform::VulkanImageContext context, const std::string& configId = kConfigId);
    // CPU-only config/processor access, with no Vulkan object creation.
    ColorPipeline();
    ~ColorPipeline();
    ColorPipeline(const ColorPipeline&) = delete;
    ColorPipeline& operator=(const ColorPipeline&) = delete;
    void setCancellation(std::function<bool()> cancellation);
    platform::VulkanSyncPoint executeSpace(const platform::VulkanImageRef& input,
        const platform::VulkanImageRef& output,
        const std::string& source, const std::string& destination, std::string* error = nullptr);
    platform::VulkanSyncPoint executeDisplay(const platform::VulkanImageRef& input,
        const platform::VulkanImageRef& output, const std::string& source = kWorkingSpace,
        const std::string& display = kPreviewDisplay, const std::string& view = kOutputView,
        std::string* error = nullptr);
private:
    std::unique_ptr<ColorGpuPass> gpu_;
};

} // namespace heisenberg::renderer::color
