#include "Benchmark.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <wrl/client.h>

namespace Performance {

std::optional<ProcessMetrics> processMetrics() {
    const auto process = GetCurrentProcess();
    FILETIME creation{}, exit{}, kernel{}, user{};
    PROCESS_MEMORY_COUNTERS_EX memory{};
    DWORD handles = 0;
    if (!GetProcessTimes(process, &creation, &exit, &kernel, &user) ||
        !GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) ||
        !GetProcessHandleCount(process, &handles))
        return std::nullopt;

    auto ticks = [](FILETIME time) {
        return (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
    };
    return ProcessMetrics{(ticks(kernel) + ticks(user)) / 10000.0, memory.PeakWorkingSetSize,
                          memory.PrivateUsage, handles};
}

std::optional<std::uint64_t> localVideoBytes(ID3D11Device* device) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> memory;
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter.As(&memory)) ||
        FAILED(memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage)))
        return std::nullopt;
    return usage.CurrentUsage;
}

} // namespace Performance
