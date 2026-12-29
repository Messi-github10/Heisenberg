#include "EncoderSelection.hpp"
#include <Media/Encoder/Backend/EncoderDevice.hpp>
#include <Resources/ResourceSystem.hpp>
#include <algorithm>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace heisenberg::encoding_detail {
namespace {
bool supports(const std::string& name, AVPixelFormat format) {
    const auto* codec = avcodec_find_encoder_by_name(name.c_str());
    if (!codec) {
        return false;
    }
    const void* formats = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &formats, &count) < 0) {
        return false;
    }
    auto list = static_cast<const AVPixelFormat*>(formats);
    return list && std::find(list, list + count, format) != list + count;
}

std::optional<uint64_t> plannedRenderDevice() {
    auto& system = resource::applicationResources();
    if (const auto active = system.snapshot().vulkan; active.generation) {
        return active.id;
    }
    const auto& policy = system.config();
    // Mirror videoDevice(Vulkan) without consuming a GPU lease during preflight.
    resource::DeviceRequest request;
    request.render = policy.render;
    request.host = policy.host;
    if (!request.host && policy.decode.policy == resource::Policy::Require) {
        request.decode = policy.decode;
    }
    auto plans = system.select(request);
    if (plans && !plans.value.empty() && plans.value.front().render) {
        return plans.value.front().render;
    }
    return {};
}
} // namespace

EncoderInventory queryEncoders(const ExportTarget& target) {
    EncoderInventory inventory;
    const bool hevc = target.videoCodec == ExportVideoCodec::H265;
    const bool hdr = target.delivery.hdr();
    if (target.backend != EncoderBackend::Software) {
        inventory.renderDevice = plannedRenderDevice();
        for (const auto& [backend, suffix] :
             {std::pair{EncoderBackend::NVENC, "nvenc"},
              {EncoderBackend::AMF, "amf"},
              {EncoderBackend::QSV, "qsv"}}) {
            if (target.backend != EncoderBackend::Auto && target.backend != backend) {
                continue;
            }
            const auto name = std::string(hevc ? "hevc_" : "h264_") + suffix;
            const bool available = supports(name, hdr ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12);
            inventory.hardware.push_back(
                {name, available ? encoderDevices(name) : std::vector<uint64_t>{}, available}
            );
        }
    }
    const auto name = hevc ? "libx265" : "libx264";
    inventory.software = {name, {}, supports(name, hdr ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P)};
    return inventory;
}

void selectEncoders(ResolvedExportTarget& r, PreflightReport& report, const EncoderInventory& inventory) {
    const auto& s = r.settings;
    const bool hdr = s.delivery.hdr();
    const auto firstWarning = report.warnings.size();
    r.candidates.clear();
    r.renderLuid = inventory.renderDevice;
    for (const auto& encoder : inventory.hardware) {
        if (s.backend == EncoderBackend::Software) {
            break;
        }
        const auto& name = encoder.name;
        const bool shared = name.ends_with("_nvenc") || name.ends_with("_amf");
        if (hdr && (!shared || s.delivery.mastering)) {
            report.warnings.push_back(name + " lacks a verified Main10 or HDR10 metadata path");
            continue;
        }
        if (!encoder.supportsInput) {
            report.warnings.push_back(name + (hdr ? " cannot accept P010" : " cannot accept NV12"));
            continue;
        }
        if (!s.bitRate) {
            report.warnings.push_back(name + " requires a target bit rate and cannot guarantee software CRF");
            continue;
        }
        if (encoder.devices.empty()) {
            report.warnings.push_back(name + " has no compatible adapter");
            continue;
        }
        if (shared && !r.renderLuid) {
            report.pending.push_back({s.outputPath, "prepare", "Confirm shared GPU for " + name});
        }
        for (auto id : encoder.devices) {
            if (s.adapterLuid && *s.adapterLuid != id) {
                continue;
            }
            if (shared && r.renderLuid && *r.renderLuid != id) {
                report.warnings.push_back(
                    name + " requires the same render and encoder adapter (render " +
                    std::to_string(*r.renderLuid) + ", encoder " + std::to_string(id) + ")"
                );
                continue;
            }
            r.candidates.push_back({name, id});
        }
    }
    if ((s.backend == EncoderBackend::Software || (!hdr && s.backend == EncoderBackend::Auto) ||
         s.allowSoftwareFallback) &&
        !s.adapterLuid && inventory.software.supportsInput) {
        r.candidates.push_back({inventory.software.name});
    }
    if (r.candidates.empty()) {
        const std::string reason =
            report.warnings.size() > firstWarning
                ? report.warnings[firstWarning]
                : "No permitted encoder supports the requested adapter, rate control and pixel format";
        report.errors.push_back({"backend", reason, s.outputPath});
        return;
    }
    r.transfer = encoderTransfer(r.candidates.front().name, hdr);
}
} // namespace heisenberg::encoding_detail
