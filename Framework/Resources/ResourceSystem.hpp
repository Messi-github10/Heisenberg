#pragma once

#include "Device/DeviceManager.hpp"
#include "Software/CpuBufferPool.hpp"
#include "Monitor/ResourceMonitor.hpp"

#include <set>

#include "ResourceConfig.hpp"
#include "Pool/ResourcePool.hpp"

namespace heisenberg::resource {
class ResourceSystem {
    ResourceConfig config_;
    ResourceBudget budget_;
    gpu::PoolRegistry pools_;
    CpuBufferPool cpu_;
    ResourceMonitor monitor_;
    std::unique_ptr<IDeviceProvider> provider_;
    DeviceManager manager_;
    DeviceLease activeVulkan_;
    DeviceKey lastInput_;
    Transfer lastTransfer_{};
    std::mutex recovery_;
    std::mutex enumeration_, failures_;
    std::set<std::pair<DeviceId, Api>> lost_;
    std::atomic<bool> closed_{}, pressured_{};

  public:
    explicit ResourceSystem(ResourceConfig = {}, std::unique_ptr<IDeviceProvider> = {});
    ~ResourceSystem();
    ResourceSystem(const ResourceSystem&) = delete;

    const ResourceConfig& config() const {
        return config_;
    }

    gpu::ResourcePoolLease borrowPool(gpu::IResourceBackend& backend) {
        return pools_.borrow(backend);
    }

    Devices start(bool validation = false);

    Devices devices() const {
        return manager_.devices();
    }

    Result<std::vector<DevicePlan>> select(const DeviceRequest&);
    Result<DeviceLease> acquire(DeviceId, Api, const Request& = {});
    Result<DeviceLease> videoDevice(Api, bool validation = false);

    Result<Reservation> reserve(Batch b, const Request& r = {}) {
        return budget_.reserve(std::move(b), r);
    }

    Result<CpuBuffer> borrowCpu(CpuRequest b, const Request& r = {}) {
        return cpu_.borrow(b, r);
    }

    Subscription subscribe(Listener f) {
        return monitor_.subscribe(std::move(f));
    }

    void sample();
    void monitor(std::stop_token);

    bool allowPrefetch() const {
        return !closed_ && !pressured_;
    }

    Snapshot snapshot();
    void recordTransfer(DeviceKey, Transfer);
    bool reportVulkanLoss(int64_t, std::string);
    bool reportFailure(DeviceKey, int64_t, std::string);
    std::map<DeviceKey, size_t> shutdown(Deadline deadline = {});
};

// Bind on the host thread before starting clients. Join those clients before
// destroying the binding. Standalone clients have a lazy process default.
class ApplicationResources {
  public:
    explicit ApplicationResources(ResourceSystem&);
    ~ApplicationResources();
    ApplicationResources(const ApplicationResources&) = delete;
    ApplicationResources& operator=(const ApplicationResources&) = delete;
};

ResourceSystem& applicationResources();
} // namespace heisenberg::resource
