#include <Resources/ResourceSystem.hpp>

#include <condition_variable>

#include "DXGIAdapterEnumerator.hpp"

#include <Resources/Runtime/Vulkan/VulkanContext.hpp>

#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

namespace heisenberg::resource {
using Microsoft::WRL::ComPtr;

namespace {
template <class F> void adapters(F visit) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return;
    }
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) {
            break;
        }
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(adapter->GetDesc1(&d))) {
            continue;
        }
        DeviceId id{};
        std::memcpy(&id, &d.AdapterLuid, sizeof(id));
        visit(adapter, d, id);
    }
}
} // namespace

std::vector<DeviceInfo> enumerateAdapters(bool validation) {
    std::vector<DeviceInfo> items;
    adapters([&](auto&, auto& d, DeviceId id) {
        char name[512]{};
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name), nullptr, nullptr);
        items.push_back(
            {id, name, d.VendorId, d.DeviceId, d.DedicatedVideoMemory, d.SharedSystemMemory,
             bool(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE), true}
        );
    });
    try {
        auto owner = renderer::VulkanContext::shared();
        auto& ctx = *owner;
        ctx.initLoader();
        ctx.createInstance(validation);
        auto devices = ctx.vkInstance().enumeratePhysicalDevices();
        std::vector<vk::PhysicalDeviceIDProperties> ids(devices.size());
        for (size_t i = 0; i < devices.size(); ++i) {
            vk::PhysicalDeviceProperties2 props;
            props.pNext = &ids[i];
            devices[i].getProperties2(&props);
        }
        for (size_t i = 0; i < devices.size(); ++i) {
            auto& native = ids[i];
            auto props = devices[i].getProperties();
            DeviceId id{};
            std::memcpy(&id, native.deviceLUID.data(), sizeof(id));
            auto same = [&](auto& other) {
                return other.deviceLUIDValid && other.deviceLUID == native.deviceLUID;
            };
            bool match = native.deviceLUIDValid && native.deviceNodeMask == 1 &&
                         std::ranges::count_if(ids, same) == 1 &&
                         std::ranges::count(items, id, &DeviceInfo::id) == 1;
            if (!match) {
                id = 14695981039346656037ull;
                for (auto b : native.deviceUUID) {
                    id = (id ^ b) * 1099511628211ull;
                }
                items.push_back({id, props.deviceName.data(), props.vendorID, props.deviceID});
            }
            auto& item = match ? *std::ranges::find(items, id, &DeviceInfo::id) : items.back();
            item.nodes = native.deviceNodeMask;
            item.vulkan = true;
            item.matched = match;
            item.uuid = native.deviceUUID;
            item.discrete = props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
            item.software |= props.deviceType == vk::PhysicalDeviceType::eCpu;
        }
    } catch (const std::exception&) { /* DXGI remains usable without Vulkan. */
    }
    return items;
}

std::vector<Observation> readMemory(const ResourceBudget& ledger) {
    std::vector<Observation> result;
    adapters([&](auto& adapter, auto& d, DeviceId id) {
        ComPtr<IDXGIAdapter3> gpu;
        if (FAILED(adapter.As(&gpu)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            return;
        }
        for (auto group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            Domain domain{group == DXGI_MEMORY_SEGMENT_GROUP_LOCAL ? Kind::Local : Kind::NonLocal, id};
            auto boundary = ledger.boundary(domain);
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(gpu->QueryVideoMemoryInfo(0, group, &info))) {
                result.push_back(
                    {domain, info.Budget, info.CurrentUsage, info.CurrentReservation,
                     info.AvailableForReservation, boundary}
                );
            }
        }
    });
    return result;
}

void monitorAdapters(
    std::stop_token stop,
    std::chrono::milliseconds period,
    const std::function<bool(bool)>& onSample
) {
    // Budget events are coalesced by a shared auto-reset event. A timeout
    // still covers adapters without notification support and process RAM.
    struct Wake {
        HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        ~Wake() {
            if (handle) {
                CloseHandle(handle);
            }
        }
    } wake;

    struct Registration {
        ComPtr<IDXGIAdapter3> adapter;
        DWORD cookie{};
        bool registered{};

        ~Registration() {
            if (registered) {
                adapter->UnregisterVideoMemoryBudgetChangeNotification(cookie);
            }
        }
    };

    const auto interval = std::clamp<int64_t>(period.count(), 1, INT32_MAX);
    std::stop_callback signal(stop, [&] {
        if (wake.handle) {
            SetEvent(wake.handle);
        }
    });
    ComPtr<IDXGIFactory1> topology;
    std::vector<std::unique_ptr<Registration>> registrations;
    while (!stop.stop_requested()) {
        bool changed = false;
        if (!topology || !topology->IsCurrent()) {
            changed = bool(topology);
            topology.Reset();
            registrations.clear();
            CreateDXGIFactory1(IID_PPV_ARGS(&topology));
            if (wake.handle) {
                adapters([&](auto& adapter, auto& desc, DeviceId) {
                    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
                        return;
                    }
                    auto registration = std::make_unique<Registration>();
                    if (FAILED(adapter.As(&registration->adapter))) {
                        return;
                    }
                    registration->registered =
                        SUCCEEDED(registration->adapter->RegisterVideoMemoryBudgetChangeNotificationEvent(
                            wake.handle, &registration->cookie
                        ));
                    if (registration->registered) {
                        registrations.push_back(std::move(registration));
                    }
                });
            }
        }
        if (!onSample(changed)) {
            break;
        }
        if (wake.handle && WaitForSingleObject(wake.handle, DWORD(interval)) != WAIT_FAILED) {
            continue;
        }
        std::mutex mutex;
        std::condition_variable_any tick;
        std::unique_lock lock(mutex);
        tick.wait_for(lock, stop, std::chrono::milliseconds(interval), [] { return false; });
    }
}
} // namespace heisenberg::resource
