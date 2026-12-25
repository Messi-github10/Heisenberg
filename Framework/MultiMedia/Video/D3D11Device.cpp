#include "D3D11Device.hpp"
#include <ResourceSystem/D3D11/D3D11Context.hpp>
#include <d3d11.h>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}
namespace heisenberg {
AVBufferRef* wrapD3D11Device(const resource::DeviceLease& lease, bool decode) {
    auto native = lease.context<renderer::D3D11Context>();
    auto pinned = native ? native->acquireDevice() : nullptr;
    auto* device = pinned.get();
    if (!device) return nullptr;
    AVBufferRef* deviceRef = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!deviceRef) return nullptr;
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
    if (decode) deviceContext->BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    if (av_hwdevice_ctx_init(deviceRef) < 0) av_buffer_unref(&deviceRef);
    return deviceRef;
}
} // namespace heisenberg
