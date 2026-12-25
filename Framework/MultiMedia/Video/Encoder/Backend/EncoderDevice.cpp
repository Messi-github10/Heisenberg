#include <MultiMedia/Video/D3D11Device.hpp>
#include <ResourceSystem/ResourceSystem.hpp>
#include "EncoderDevice.hpp"
#include <MultiMedia/Video/Encoder/EncoderInternal.hpp>
#include <dxgi1_4.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace heisenberg::encoding_detail {
using Microsoft::WRL::ComPtr;
namespace {
uint64_t identity(LUID luid) {
    uint64_t result;
    static_assert(sizeof(result) == sizeof(luid));
    std::memcpy(&result, &luid, sizeof(result));
    return result;
}
template <class Visitor> void enumerate(const std::string& name, Visitor visit) {
    const UINT vendor = name.ends_with("_nvenc") ? 0x10de : name.ends_with("_amf") ? 0x1002 : 0x8086;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || desc.VendorId != vendor || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            continue;
        if (visit(identity(desc.AdapterLuid), i)) break;
    }
}
} // namespace

std::vector<uint64_t> encoderDevices(const std::string& name) {
    std::vector<uint64_t> result;
    enumerate(name, [&](uint64_t id, UINT) {
        if (id) result.push_back(id);
        return false;
    });
    std::ranges::sort(result);
    return result;
}

void bindEncoderDevice(AVCodecContext& codec, const std::string& name, uint64_t luid) {
    auto& resources = resource::applicationResources();
    if (!resources.devices().version) resources.start();
    auto lease = resources.acquire(luid,resource::Api::D3D11,{"encoder",resource::Deadline::max()});
    if (!lease) throw EncodingError("Selected encoder adapter unavailable");
    AVBufferRef* device = wrapD3D11Device(lease.value,false);
    if (!device) throw EncodingError("Cannot initialize encoder D3D11 context");
    codec.hw_device_ctx = device;
    auto* hw = reinterpret_cast<AVHWDeviceContext*>(device->data);
    auto* d3d = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!d3d->device || FAILED(d3d->device->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)) || identity(desc.AdapterLuid) != luid)
        throw EncodingError("Cannot confirm encoder adapter LUID");
    if (name.ends_with("_qsv")) {
        AVBufferRef* qsv = nullptr;
        check(av_hwdevice_ctx_create_derived(&qsv, AV_HWDEVICE_TYPE_QSV, device, 0), "derive QSV device");
        av_buffer_unref(&codec.hw_device_ctx);
        codec.hw_device_ctx = qsv;
    }
}
} // namespace heisenberg::encoding_detail
