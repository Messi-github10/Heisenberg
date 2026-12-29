#include "Monitor.hpp"
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>

namespace heisenberg::output {
namespace {
using Microsoft::WRL::ComPtr;

bool readOutput(HMONITOR monitor, float& peak) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return false;
    }
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) {
            break;
        }
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(j, &output))) {
                break;
            }
            ComPtr<IDXGIOutput6> six;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output.As(&six)) && SUCCEEDED(six->GetDesc1(&desc)) && desc.Monitor == monitor) {
                peak = desc.MaxLuminance;
                return desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            }
        }
    }
    return false;
}
} // namespace

DisplayState displayState(void* window) {
    DisplayState state;
    auto monitor = MonitorFromWindow(static_cast<HWND>(window), MONITOR_DEFAULTTONEAREST);
    state.monitor = monitor;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return state;
    }
    UINT32 paths{}, modes{};
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS) {
        return state;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> active(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> timings(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, active.data(), &modes, timings.data(), nullptr) !=
        ERROR_SUCCESS) {
        return state;
    }
    for (UINT32 i = 0; i < paths; ++i) {
        const auto& path = active[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId,
            path.sourceInfo.id
        };
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            _wcsicmp(source.viewGdiDeviceName, info.szDevice)) {
            continue;
        }
        const auto& target = path.targetInfo;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(white), target.adapterId, target.id
        };
        if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS) {
            state.sdrWhite = white.SDRWhiteLevel * 0.08f;
        }
        bool pq = readOutput(monitor, state.peak);
#if NTDDI_VERSION >= NTDDI_WIN11_GA
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 hdr{};
        hdr.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(hdr), target.adapterId, target.id
        };
        if (DisplayConfigGetDeviceInfo(&hdr.header) == ERROR_SUCCESS) {
            state.supported = hdr.highDynamicRangeSupported;
            state.active = state.supported && hdr.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
            return state;
        }
#endif
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color{};
        color.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(color), target.adapterId, target.id
        };
        if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS) {
            state.supported = color.advancedColorSupported && !color.wideColorEnforced;
            state.active = state.supported && color.advancedColorEnabled && pq;
        }
        break;
    }
    return state;
}

void MonitorSelection::begin(
    MonitorMode mode,
    bool managed,
    bool hdrProject,
    const DisplayState& display,
    SurfaceModes formats
) {
    available_ = formats;
    retriable_ = paused_ = false;
    actual_.reset();
    reason_.clear();
    const bool hdr = mode == MonitorMode::Hdr || (mode == MonitorMode::Auto && hdrProject);
    if (!hdr || !managed || !display.supported || !display.active || !formats.extended) {
        available_.scRgb = available_.pq = false;
        if (hdr) {
            if (!managed) {
                reason_ = "select managed video";
            } else if (!display.supported) {
                reason_ = "HDR display unavailable";
            } else if (!display.active) {
                reason_ = "Windows HDR inactive";
            } else {
                reason_ = "Vulkan extended color unavailable";
            }
        }
    } else if (!available_.scRgb && !available_.pq) {
        reason_ = "HDR surface unavailable";
    }
    choose();
}

void MonitorSelection::choose() {
    actual_.reset();
    if (available_.scRgb) {
        candidate_ = MonitorPath::ScRgb;
    } else if (available_.pq) {
        candidate_ = MonitorPath::Pq;
    } else if (available_.sdr) {
        candidate_ = MonitorPath::Sdr;
    } else {
        suspend("no verified SDR surface");
        return;
    }
    status_ = "Checking display surface";
}

void MonitorSelection::reject() {
    if (paused_) {
        return;
    }
    retriable_ = true;
    if (candidate_ == MonitorPath::ScRgb) {
        available_.scRgb = false;
        reason_ = "scRGB surface rejected";
    } else if (candidate_ == MonitorPath::Pq) {
        available_.pq = false;
        reason_ = "HDR surface rejected";
    } else {
        available_.sdr = false;
    }
    choose();
}

void MonitorSelection::confirm() {
    if (paused_ || actual_ == candidate_) {
        return;
    }
    actual_ = candidate_;
    status_ = candidate_ == MonitorPath::ScRgb ? "HDR scRGB"
              : candidate_ == MonitorPath::Pq  ? "HDR PQ"
                                               : "SDR";
    if (!reason_.empty()) {
        status_ += " (" + reason_ + ")";
    }
}

void MonitorSelection::suspend(const std::string& reason) {
    paused_ = true;
    actual_.reset();
    status_ = "Presentation paused (" + reason + ")";
}
} // namespace heisenberg::output
