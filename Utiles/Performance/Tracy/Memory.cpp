#include "../Performance.hpp"
#include <windows.h>
#include <psapi.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <condition_variable>
#include <thread>
#include <mutex>

namespace Performance {
using Microsoft::WRL::ComPtr;
namespace {
std::mutex mutex;
ComPtr<IDXGIAdapter3> adapter;

void plot(const char* name, uint64_t bytes) {
    TracyPlot(name, static_cast<int64_t>(bytes));
}
}

void releaseAdapter() {
    std::lock_guard lock(mutex);
    adapter.Reset();
}

bool monitorAdapter(const uint8_t* id) {
    std::lock_guard lock(mutex);
    adapter.Reset();
    if (!active() || !id) return false;
    LUID luid{};
    std::memcpy(&luid, id, sizeof(luid));
    ComPtr<IDXGIFactory4> factory;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter))) ||
        FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
        adapter.Reset();
        return false;
    }
    return true;
}

void sampleMemory(std::stop_token stop) {
    tracy::SetThreadName("Performance.Memory");
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    while (!stop.stop_requested()) {
        PROCESS_MEMORY_COUNTERS_EX p{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof(p))) {
            plot("Process/WorkingSet", p.WorkingSetSize);
            plot("Process/PrivateBytes", p.PrivateUsage);
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
            plot("GPU/LocalUsage", info.CurrentUsage);
            plot("GPU/LocalBudget", info.Budget);
        }
        wake.wait_for(lock, stop, std::chrono::milliseconds(500), [] { return false; });
    }
}
}
