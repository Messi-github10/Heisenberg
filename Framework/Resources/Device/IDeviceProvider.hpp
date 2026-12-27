#pragma once

#include "DeviceManager.hpp"

#include <Resources/Budget/ResourceBudget.hpp>
#include <Resources/Monitor/AllocationStats.hpp>

namespace heisenberg::resource {
struct Observation {
    Domain domain;
    uint64_t budget{}, usage{}, reservation{}, available{}, boundary{};
};

// One provider per resource service. DeviceManager owns generation leases.
class IDeviceProvider {
  public:
    virtual ~IDeviceProvider() = default;
    virtual std::vector<DeviceInfo> enumerate(bool validation) = 0;
    virtual Native create(const DeviceInfo&, DeviceKey, const ResourceBudget&) = 0;
    virtual std::optional<int64_t> failure(const DeviceLease&) const = 0;
    virtual void retire() = 0;
    virtual bool resetIfIdle() = 0;
    virtual void shutdown() = 0;
    virtual std::optional<resource::gpu::AllocationStats> statistics(const DeviceLease&) const = 0;
    virtual std::vector<Observation> memory(const ResourceBudget&) const = 0;
    virtual void monitor(
        std::stop_token,
        std::chrono::milliseconds,
        const std::function<bool(bool topologyChanged)>& tick
    ) = 0;
};
} // namespace heisenberg::resource
