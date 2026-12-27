#include "FFmpegHardwareBridge.hpp"

#include <Resources/ResourceSystem.hpp>

#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

#include <Resources/Runtime/D3D11/D3D11Context.hpp>

#include <d3d11.h>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace heisenberg::video_device {
AVBufferRef* wrap(const resource::DeviceLease& lease, bool decode) {
    auto native = lease.context<renderer::D3D11Context>();
    auto pinned = native ? native->acquireDevice() : nullptr;
    auto* device = pinned.get();
    if (!device) {
        return nullptr;
    }
    AVBufferRef* deviceRef = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!deviceRef) {
        return nullptr;
    }
    auto* hw = reinterpret_cast<AVHWDeviceContext*>(deviceRef->data);
    auto* deviceContext = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
    // The codec can release its own reference before the final surface.
    hw->user_opaque = new (std::nothrow) resource::DeviceLease(lease);
    if (!hw->user_opaque) {
        av_buffer_unref(&deviceRef);
        return nullptr;
    }
    hw->free = [](AVHWDeviceContext* ref) { delete static_cast<resource::DeviceLease*>(ref->user_opaque); };
    deviceContext->lock_ctx = &renderer::D3D11Context::access(device);
    deviceContext->lock = [](void* p) { static_cast<std::recursive_mutex*>(p)->lock(); };
    deviceContext->unlock = [](void* p) { static_cast<std::recursive_mutex*>(p)->unlock(); };
    device->AddRef();
    deviceContext->device = device;
    if (decode) {
        deviceContext->BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    }
    if (av_hwdevice_ctx_init(deviceRef) < 0) {
        av_buffer_unref(&deviceRef);
    }
    return deviceRef;
}

VideoDeviceIdentity identity(const resource::DeviceLease& lease) {
    auto ctx = lease.context<renderer::D3D11Context>();
    if (!ctx) {
        return {};
    }
    auto id = ctx->identity();
    if (!id.valid) {
        resource::applicationResources().reportFailure(lease.key(), ctx->removedReason(), "D3D11 decode");
    }
    return id;
}

bool supportsDimensions(int width, int height) {
    return width <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && height <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
}

void configureDecodePool(AVHWFramesContext& frames) {
    auto* d3d = static_cast<AVD3D11VAFramesContext*>(frames.hwctx);
    d3d->BindFlags |= D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
}

uint64_t decodeLimit(const resource::DeviceLease& lease, uint64_t reservedBytes) {
    auto native = lease.context<renderer::D3D11Context>();
    auto device = native ? native->acquireDevice() : nullptr;
    if (!device) {
        return 0;
    }
    uint64_t limit = 1024ull * 1024 * 1024;
    IDXGIDevice* dxgi = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi->GetAdapter(&adapter))) {
            IDXGIAdapter3* adapter3 = nullptr;
            if (SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&adapter3)))) {
                DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
                if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage))) {
                    limit = std::min<uint64_t>(
                        usage.Budget / 2,
                        reservedBytes +
                            (usage.CurrentUsage < usage.Budget ? usage.Budget - usage.CurrentUsage : 0)
                    );
                }
                adapter3->Release();
            }
            adapter->Release();
        }
        dxgi->Release();
    }
    return limit;
}

bool validateFrame(const resource::DeviceLease& lease, const AVFrame& frame) {
    const auto* raw = &frame;
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(raw->data[0]);
    D3D11_TEXTURE2D_DESC desc{};
    ID3D11Device* owner = nullptr;
    if (raw->format == AV_PIX_FMT_D3D11 && texture && raw->hw_frames_ctx) {
        texture->GetDesc(&desc);
        texture->GetDevice(&owner);
    }
    auto native = lease.context<renderer::D3D11Context>();
    auto* device = native ? native->device() : nullptr;
    const bool valid =
        owner && owner == device && SUCCEEDED(owner->GetDeviceRemovedReason()) &&
        reinterpret_cast<uintptr_t>(raw->data[1]) < desc.ArraySize && raw->width > 0 && raw->height > 0 &&
        raw->width <= desc.Width && raw->height <= desc.Height &&
        desc.Format ==
            (reinterpret_cast<AVHWFramesContext*>(raw->hw_frames_ctx->data)->sw_format == AV_PIX_FMT_P010
                 ? DXGI_FORMAT_P010
                 : DXGI_FORMAT_NV12);
    if (owner) {
        owner->Release();
    }
    return valid;
}

using Microsoft::WRL::ComPtr;

namespace {
uint64_t adapterId(LUID luid) {
    uint64_t result;
    static_assert(sizeof(result) == sizeof(luid));
    std::memcpy(&result, &luid, sizeof(result));
    return result;
}
} // namespace

bool matchesAdapter(AVBufferRef* device, uint64_t luid) {
    auto* hw = reinterpret_cast<AVHWDeviceContext*>(device->data);
    auto* d3d = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    return d3d->device && SUCCEEDED(d3d->device->QueryInterface(IID_PPV_ARGS(&dxgi))) &&
           SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc)) &&
           adapterId(desc.AdapterLuid) == luid;
}
} // namespace heisenberg::video_device
