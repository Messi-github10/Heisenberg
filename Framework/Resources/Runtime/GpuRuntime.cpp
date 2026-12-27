#include "GpuRuntime.hpp"

#include <Resources/Runtime/DXGI/DXGIAdapterEnumerator.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>

#include <cstring>
#include <stdexcept>

namespace heisenberg::renderer {
using namespace resource;

namespace {
class GpuDeviceProvider final : public IDeviceProvider {
    // Enumeration and device-loss callbacks may run on different threads.
    std::mutex mutex_;
    std::shared_ptr<VulkanContext> vulkan_;

  public:
    std::vector<DeviceInfo> enumerate(bool validation) override {
        {
            std::lock_guard lock(mutex_);
            vulkan_ = VulkanContext::shared();
        }
        return enumerateAdapters(validation);
    }

    Native create(const DeviceInfo& info, DeviceKey key, const ResourceBudget& budget) override {
        if (key.api == Api::D3D11) {
            auto context = std::make_shared<D3D11Context>(info.id, key.generation);
            context->createDevice();
            auto identity = context->identity();
            if (!identity.valid || identity.adapter != info.id) {
                throw std::runtime_error("D3D11 adapter validation failed");
            }
            return context;
        }
        auto context = VulkanContext::shared();
        context->createDevice(info.uuid);
        context->allocator(&budget, info.id);
        return context;
    }

    std::optional<int64_t> failure(const DeviceLease& lease) const override {
        if (lease.key().api != Api::D3D11) {
            return {};
        }
        auto ctx = lease.context<D3D11Context>();
        if (!ctx || !ctx->identity().valid) {
            return ctx ? ctx->removedReason() : 0;
        }
        return {};
    }

    void retire() override {
        std::shared_ptr<VulkanContext> owner;
        {
            std::lock_guard lock(mutex_);
            owner = vulkan_;
        }
        if (owner) {
            owner->retire();
        }
    }

    bool resetIfIdle() override {
        std::lock_guard lock(mutex_);
        if (vulkan_.use_count() > 1) {
            return false;
        }
        vulkan_.reset();
        return true;
    }

    void shutdown() override {
        std::lock_guard lock(mutex_);
        vulkan_.reset();
    }

    std::optional<resource::gpu::AllocationStats> statistics(const DeviceLease& lease) const override {
        if (auto ctx = lease.context<VulkanContext>()) {
            try {
                return ctx->allocator().statsReader()(false);
            } catch (const std::logic_error&) { /* retired during capture */
            }
        }
        return {};
    }

    std::vector<Observation> memory(const ResourceBudget& ledger) const override {
        return readMemory(ledger);
    }

    void monitor(
        std::stop_token stop,
        std::chrono::milliseconds period,
        const std::function<bool(bool)>& tick
    ) override {
        monitorAdapters(stop, period, tick);
    }
};
} // namespace

std::unique_ptr<IDeviceProvider> createGpuDeviceProvider() {
    return std::make_unique<GpuDeviceProvider>();
}

bool isRenderDevice(DeviceKey key) {
    return key.api == Api::Vulkan;
}

void prepareGraphicsLoader() {
    VulkanContext::shared()->initLoader();
}

std::optional<uint64_t> renderAdapterId() {
    auto vk = VulkanContext::shared();
    if (!vk->deviceLuidValid()) {
        return {};
    }
    uint64_t id;
    std::memcpy(&id, vk->deviceLuid().data(), sizeof(id));
    return id;
}
} // namespace heisenberg::renderer

namespace heisenberg::resource {
namespace {
std::atomic<ResourceSystem*> host{};
}

ApplicationResources::ApplicationResources(ResourceSystem& system) {
    ResourceSystem* empty = nullptr;
    if (!host.compare_exchange_strong(empty, &system)) {
        throw std::logic_error("Application resources already bound");
    }
}

ApplicationResources::~ApplicationResources() {
    host.store(nullptr);
}

ResourceSystem& applicationResources() {
    if (auto* owner = host.load()) {
        return *owner;
    }
    static ResourceSystem resources({}, renderer::createGpuDeviceProvider());
    return resources;
}
} // namespace heisenberg::resource
