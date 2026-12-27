#include <RenderEngine/Interop/FFmpegHardwareBridge.hpp>
#include <Resources/ResourceSystem.hpp>

#include "EncoderDevice.hpp"

#include <algorithm>

#include <Media/Encoder/EncoderInternal.hpp>
extern "C" {
#include <libavutil/hwcontext.h>
}

namespace heisenberg::encoding_detail {
std::vector<uint64_t> encoderDevices(const std::string& name) {
    const uint32_t vendor = name.ends_with("_nvenc") ? 0x10de : name.ends_with("_amf") ? 0x1002 : 0x8086;
    auto& resources = resource::applicationResources();
    auto devices = resources.devices();
    if (!devices.version) {
        devices = resources.start();
    }
    std::vector<uint64_t> adapters;
    for (const auto& device : devices.items) {
        if (device.id && (name.ends_with("_amf") ? device.vulkan : device.d3d) && !device.software &&
            device.vendor == vendor) {
            adapters.push_back(device.id);
        }
    }
    std::ranges::sort(adapters);
    return adapters;
}

void bindEncoderDevice(AVCodecContext& codec, const std::string& name, uint64_t luid) {
    auto& resources = resource::applicationResources();
    if (!resources.devices().version) {
        resources.start();
    }
    auto lease = resources.acquire(luid, resource::Api::D3D11, {"encoder", resource::Deadline::max()});
    if (!lease) {
        throw EncodingError("Selected encoder adapter unavailable");
    }
    AVBufferRef* device = video_device::wrap(lease.value, false);
    if (!device) {
        throw EncodingError("Cannot initialize encoder D3D11 context");
    }
    codec.hw_device_ctx = device;
    if (!video_device::matchesAdapter(device, luid)) {
        throw EncodingError("Cannot confirm encoder adapter LUID");
    }
    if (name.ends_with("_qsv")) {
        AVBufferRef* qsv = nullptr;
        check(av_hwdevice_ctx_create_derived(&qsv, AV_HWDEVICE_TYPE_QSV, device, 0), "derive QSV device");
        av_buffer_unref(&codec.hw_device_ctx);
        codec.hw_device_ctx = qsv;
    }
}
} // namespace heisenberg::encoding_detail
