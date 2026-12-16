#include "GpuPerformance.hpp"
#include "TracyContext.hpp"

namespace Performance {
namespace {

class GpuPerformanceImpl final : public IGpuPerformance {
public:
    GpuPerformanceImpl(TracyContext& ctx, const GpuPerformanceConfig& cfg)
        : context(ctx), handle(ctx.createGpu(cfg)) {}

    ~GpuPerformanceImpl() override {
        context.destroyGpu(handle);
    }

    void begin(Zone& zone, Site& site, VkCommandBuffer cmd) override {
        context.beginGpu(handle, zone, site, cmd);
    }

    void collect(VkCommandBuffer cmd) override {
        context.collect(handle, cmd);
    }

private:
    TracyContext& context;
    TracyContext::GpuHandle* handle;
};

}

std::unique_ptr<IGpuPerformance> makeGpuPerformance(TracyContext& ctx, const GpuPerformanceConfig& cfg) {
    if (!cfg.timestampBits || !cfg.physical || !cfg.device || !cfg.queue || !cfg.scratch)
        return {};
    return std::make_unique<GpuPerformanceImpl>(ctx, cfg);
}

}
