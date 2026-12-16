#pragma once

#include "IPerformance.hpp"
#include <volk.h>

namespace Performance {

struct GpuPerformanceConfig {
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    VkCommandBuffer scratch;
    uint32_t timestampBits;
};

class IGpuPerformance {
public:
    virtual ~IGpuPerformance() = default;
    virtual void begin(Zone&, Site&, VkCommandBuffer) = 0;
    virtual void collect(VkCommandBuffer) = 0;
};

namespace detail { class GpuScope; }

class GpuPerformance {
public:
    GpuPerformance(VkPhysicalDevice physical, VkDevice device, VkQueue queue, VkCommandBuffer scratch, uint32_t bits) {
#ifdef HB_PERFORMANCE_ENABLED
        if (bits && physical && device && queue && scratch) {
            auto owner = detail::acquire();
            if (!owner) return;
            auto handle = owner->createGpuPerformance({physical, device, queue, scratch, bits});
            if (handle) state = std::make_shared<State>(std::move(owner), std::move(handle));
        }
#endif
    }

    GpuPerformance(const GpuPerformance&) = delete;
    GpuPerformance& operator=(const GpuPerformance&) = delete;

    IGpuPerformance* get() const {
        return state ? state->handle.get() : nullptr;
    }

    void collect(VkCommandBuffer cmd) {
        if (state) state->handle->collect(cmd);
    }

private:
    friend class detail::GpuScope;
    struct State {
        std::shared_ptr<IPerformance> owner;
        std::unique_ptr<IGpuPerformance> handle;
    };
    std::shared_ptr<State> state;
};

namespace detail {
class GpuScope {
public:
    bool pin(const GpuPerformance& gpu) {
        state = gpu.state;
        return bool(state);
    }
    void begin(Site& site, VkCommandBuffer cmd) {
        state->handle->begin(zone, site, cmd);
    }

private:
    // End the zone before releasing the GPU handle and its session.
    std::shared_ptr<GpuPerformance::State> state;
    Zone zone;
};
}

inline bool monitorAdapter(const uint8_t* luid) {
    auto owner = detail::acquire();
    return owner && owner->monitorAdapter(luid);
}

}
