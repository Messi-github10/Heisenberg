#pragma once
#include "Performance.hpp"
#ifdef HB_PERFORMANCE_ENABLED
#include <volk.h>
#include <tracy/TracyVulkan.hpp>
namespace Performance {
// The caller owns queue synchronization and supplies a resettable primary buffer.
class Gpu {
public:
    Gpu(VkPhysicalDevice physical, VkDevice device, VkQueue queue, VkCommandBuffer scratch,
        uint32_t timestampBits) {
        if (active() && timestampBits)
            ctx = TracyVkContext(physical, device, queue, scratch);
    }
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    ~Gpu() { if (ctx) TracyVkDestroy(ctx); }
    void collect(VkCommandBuffer cmd) { if (ctx) TracyVkCollect(ctx, cmd); }
    TracyVkCtx get() const { return ctx; }
private:
    TracyVkCtx ctx{};
};
bool monitorAdapter(const uint8_t* luid);
}
#define PERF_GPU_SCOPE(gpu,cmd,label) \
    static constexpr tracy::SourceLocationData TracyConcat(hbGpuLoc,__LINE__) \
        {label, TracyFunction, __FILE__, __LINE__, 0}; \
    std::optional<tracy::VkCtxScope> TracyConcat(hbGpuZone,__LINE__); \
    if (auto* c = (gpu).get()) TracyConcat(hbGpuZone,__LINE__).emplace( \
        c, &TracyConcat(hbGpuLoc,__LINE__), cmd, true)
#else
#define PERF_GPU_SCOPE(...) ((void)0)
#endif
