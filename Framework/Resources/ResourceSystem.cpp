#include <Utiles/Performance/IPerformance.hpp>

#include "ResourceSystem.hpp"

#include <condition_variable>
#include <algorithm>
#include <stdexcept>

namespace heisenberg::resource {
ResourceSystem::ResourceSystem(ResourceConfig config, std::unique_ptr<IDeviceProvider> provider)
    : config_(config), cpu_(budget_, config.cacheLimit), provider_(std::move(provider)),
      manager_([this](auto& d, auto k) { return provider_ ? provider_->create(d, k, budget_) : Native{}; }) {
    budget_.configure({}, config.cpuLimit);
    budget_.configure({Kind::EncodeSlots}, config.encodeSlots);
    budget_.configure({Kind::RenderSlots}, config.renderSlots);
}

ResourceSystem::~ResourceSystem() {
    shutdown();
}

void ResourceSystem::monitor(std::stop_token stop) {
    auto tick = [this](bool changed) {
        if (closed_) {
            return false;
        }
        if (changed && devices().version) {
            start();
        }
        sample();
        return !closed_;
    };
    if (provider_) {
        return provider_->monitor(stop, config_.interval, tick);
    }
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    while (!stop.stop_requested() && tick(false)) {
        wake.wait_for(lock, stop, std::max(config_.interval, std::chrono::milliseconds(1)), [] {
            return false;
        });
    }
}

Devices ResourceSystem::start(bool validation) {
    std::unique_lock lock(enumeration_);
    DeviceKey removed;
    if (!closed_) {
        auto items = provider_ ? provider_->enumerate(validation) : std::vector<DeviceInfo>{};
        for (auto& d : items) {
            budget_.configure({Kind::DecodeSlots, d.id}, config_.decodeSlots);
            budget_.configure({Kind::Local, d.id}, config_.gpuLimit);
            budget_.configure({Kind::NonLocal, d.id}, config_.gpuLimit);
        }
        std::lock_guard guard(failures_);
        const auto previous = activeVulkan_.key();
        manager_.publish(std::move(items));
        if (previous.generation && !activeVulkan_) {
            // The old lease no longer grants access. Freeze the native queues
            // through our generation owner before notifying presentation.
            provider_->retire();
            activeVulkan_ = {};
            removed = previous;
            lost_.insert({previous.id, previous.api});
        }
    }
    auto result = devices();
    lock.unlock();
    if (removed.generation) {
        monitor_.notify({Event::Type::Lost, removed, 0, "Adapter topology changed"});
    }
    return result;
}

Result<std::vector<DevicePlan>> ResourceSystem::select(const DeviceRequest& r) {
    if (closed_) {
        return {{}, Error::Closed};
    }
    auto current = devices();
    if (!current.version) {
        current = start();
    }
    return resource::select(current, r);
}

Result<DeviceLease> ResourceSystem::acquire(DeviceId id, Api api, const Request& request) {
    if (closed_) {
        return {{}, Error::Closed};
    }
    bool retry;
    {
        std::lock_guard lock(failures_);
        retry = lost_.contains({id, api});
        // A removed card can disappear from the next choice list altogether.
        // Drain its device before trying another adapter with global dispatch.
        if (api == Api::Vulkan && !activeVulkan_) {
            retry |= std::ranges::any_of(lost_, [](const auto& k) { return k.second == Api::Vulkan; });
        }
    }
    if (retry) {
        std::unique_lock recovery(recovery_, std::try_to_lock);
        if (!recovery) {
            return {{}, Error::WouldBlock, "Device recovery in progress"};
        }
        if (request.stop.stop_requested()) {
            return {{}, Error::Cancelled};
        }
        if (api == Api::Vulkan) {
            std::lock_guard lock(enumeration_);
            if (provider_ && !provider_->resetIfIdle()) {
                return {{}, Error::DeviceLost, "Previous Vulkan generation still in use"};
            }
        }
        try {
            start();
        } catch (const std::exception& e) {
            return {{}, Error::DeviceLost, e.what()};
        }
    }
    auto result = manager_.acquire(id, api, request);
    if (result && provider_) {
        if (auto error = provider_->failure(result.value)) {
            reportFailure(result.value.key(), *error, "Device status");
            return {{}, Error::DeviceLost};
        }
    }
    if (result) {
        bool recovered;
        {
            std::lock_guard lock(failures_);
            if (closed_) {
                return {{}, Error::Closed};
            }
            if (!result.value) {
                return {{}, Error::DeviceLost};
            }
            if (api == Api::Vulkan) {
                activeVulkan_ = result.value;
            }
            if (api == Api::Vulkan) {
                recovered = std::erase_if(lost_, [](const auto& k) { return k.second == Api::Vulkan; }) != 0;
            } else {
                recovered = lost_.erase({id, api}) != 0;
            }
        }
        if (recovered) {
            PERF_MESSAGE("Resource.Recovered");
        }
        if (recovered) {
            monitor_.notify({Event::Type::Recovered, result.value.key()});
        }
    }
    return result;
}

Result<DeviceLease> ResourceSystem::videoDevice(Api api, bool validation) {
    if (closed_) {
        return {{}, Error::Closed};
    }
    auto current = devices();
    if (!current.version) {
        current = start(validation);
    }
    DeviceRequest request;
    request.render = config_.render;
    request.host = config_.host;
    if (api == Api::D3D11 || (!request.host && config_.decode.policy == Policy::Require)) {
        request.decode = config_.decode;
    }
    {
        std::lock_guard lock(failures_);
        if (activeVulkan_) {
            request.render = Role{Policy::Require, activeVulkan_.key().id};
        }
    }
    auto plans = resource::select(current, request);
    if (!plans && api == Api::D3D11 && plans.error == Error::Unsupported && plans.detail == "render" &&
        request.render->policy == Policy::Auto) {
        request.render.reset();
        plans = resource::select(current, request);
    }
    if (!plans) {
        return {{}, plans.error, plans.detail};
    }
    Result<DeviceLease> result{{}, Error::Unsupported};
    std::set<DeviceId> attempted;
    for (auto& plan : plans.value) {
        auto id = api == Api::D3D11 ? plan.decode : plan.render;
        if (!id) {
            break;
        }
        if (!attempted.insert(id).second) {
            continue;
        }
        result = acquire(id, api, {"video", Deadline::max()});
        if (result || result.error != Error::CreationFailed) {
            break;
        }
    }
    return result;
}

void ResourceSystem::sample() {
    if (closed_) {
        return;
    }
    PERF_SCOPE("Resource.Memory");
    monitor_.refresh(budget_, provider_.get());
    auto accounts = budget_.snapshot();
    auto state = monitor_.snapshot();
    const bool lowRam = state.availableRam && state.availableRam < config_.cacheLimit;
    bool pressure = lowRam || accounts[{}].pressure != Pressure::Normal;
    {
        std::lock_guard lock(failures_);
        auto underPressure = [&](DeviceKey key) {
            return key.generation && accounts[{Kind::Local, key.id}].pressure != Pressure::Normal;
        };
        pressure |= underPressure(activeVulkan_.key()) || underPressure(lastInput_);
    }
    pressured_ = pressure;
    PERF_PLOT("Resource.Memory.Cpu", double(accounts[{}].tracked));
    PERF_PLOT("Resource.Memory.Idle", double(cpu_.idleBytes()));
    if (pressure) {
        cpu_.trim();
    } else {
        cpu_.trim(config_.cacheLimit);
    }
}

void ResourceSystem::recordTransfer(DeviceKey key, Transfer type) {
    std::lock_guard lock(failures_);
    lastInput_ = key;
    lastTransfer_ = type;
}

Snapshot ResourceSystem::snapshot() {
    auto result = monitor_.snapshot();
    result.accounts = budget_.snapshot();
    result.idleCpu = cpu_.idleBytes();
    DeviceLease lease;
    {
        std::lock_guard lock(failures_);
        lease = activeVulkan_;
        result.lastInput = lastInput_;
        result.lastTransfer = lastTransfer_;
    }
    if (lease && provider_) {
        result.heaps = provider_->statistics(lease);
        if (result.heaps) {
            result.vulkan = lease.key();
        }
    }
    return result;
}

bool ResourceSystem::reportVulkanLoss(int64_t code, std::string stage) {
    DeviceKey key;
    {
        std::lock_guard lock(failures_);
        if (!activeVulkan_) {
            return false;
        }
        key = activeVulkan_.key();
    }
    return reportFailure(key, code, std::move(stage));
}

bool ResourceSystem::reportFailure(DeviceKey k, int64_t code, std::string stage) {
    {
        std::lock_guard lock(failures_);
        const bool active = activeVulkan_ && activeVulkan_.key() == k;
        if (!manager_.invalidate(k)) {
            return false;
        }
        if (active) {
            provider_->retire();
            activeVulkan_ = {};
        }
        lost_.insert({k.id, k.api});
    }
    PERF_MESSAGE("Resource.DeviceLost");
    monitor_.notify({Event::Type::Lost, k, code, std::move(stage)});
    return true;
}

std::map<DeviceKey, size_t> ResourceSystem::shutdown(Deadline deadline) {
    closed_ = true;
    budget_.close();
    cpu_.close();
    {
        std::lock_guard lock(failures_);
        activeVulkan_ = {};
    }
    auto report = manager_.shutdown(deadline);
    std::lock_guard lock(enumeration_);
    if (provider_) {
        provider_->shutdown();
    }
    return report;
}
} // namespace heisenberg::resource
