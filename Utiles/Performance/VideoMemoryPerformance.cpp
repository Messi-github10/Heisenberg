#include "VideoMemoryPerformance.hpp"
#include "TracyContext.hpp"
#include <windows.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstring>
#include <cstdio>

namespace Performance {

using Microsoft::WRL::ComPtr;
struct VideoMemoryPerformance::State {
    std::mutex mutex;
    ComPtr<IDXGIAdapter3> adapter;
    bool queryFailed = false;
};
VideoMemoryPerformance::VideoMemoryPerformance(TracyContext& ctx)
    : state(std::make_unique<State>()), context(ctx) {}
VideoMemoryPerformance::~VideoMemoryPerformance() = default;

bool VideoMemoryPerformance::bind(const uint8_t* id) {
    std::lock_guard lock(state->mutex);
    auto& adapter = state->adapter;
    adapter.Reset();
    state->queryFailed = false;
    if (!id) return false;
    LUID luid{};
    std::memcpy(&luid, id, sizeof(luid));
    ComPtr<IDXGIFactory4> factory;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter));
    if (SUCCEEDED(hr)) hr = adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
    if (FAILED(hr)) {
        std::fprintf(stderr, "Performance: cannot monitor DXGI adapter %08lX:%08lX (HRESULT 0x%08lX)\n",
                     static_cast<unsigned long>(luid.HighPart), luid.LowPart, static_cast<unsigned long>(hr));
        adapter.Reset();
        return false;
    }
    return true;
}

void VideoMemoryPerformance::sample() {
    std::lock_guard lock(state->mutex);
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (!state->adapter) return;
    const auto hr = state->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
    if (FAILED(hr)) {
        if (!state->queryFailed)
            std::fprintf(stderr, "Performance: video memory query failed (HRESULT 0x%08lX)\n",
                         static_cast<unsigned long>(hr));
        state->queryFailed = true;
        return;
    }
    state->queryFailed = false;
    context.plotMemory("GPU/LocalUsage", info.CurrentUsage);
    context.plotMemory("GPU/LocalBudget", info.Budget);
}

}
