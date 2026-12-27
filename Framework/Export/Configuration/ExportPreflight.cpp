#include "ExportPreflight.hpp"

#include <Export/Output/StagedOutput.hpp>
#include <Composition/Grade/GradeCompiler.hpp>
#include <Models/ClipAppearance.hpp>
#include <Models/BlendMode.hpp>
#include <Media/MediaSource/AudioStreamState.hpp>
#include <RenderEngine/Color/ColorConfiguration.hpp>

#include <algorithm>
#include <set>

#include <Media/Encoder/Backend/EncoderDevice.hpp>
#include <Media/Encoder/EncoderInternal.hpp>

#include <stdexcept>
extern "C" {
#include <libavformat/avformat.h>
}

namespace heisenberg {
namespace {
void inspectVideo(const ExportSessionConfig& config) {
    const auto& plan = config.plan;
    const auto& settings = plan.colorSettings;
    std::string error;
    if (!validateColorSettings(settings, &error)) {
        throw std::runtime_error(error);
    }
    if (!supportedColorSettings(settings) || settings.configId != renderer::color::kConfigId) {
        throw std::runtime_error("Unsupported project color policy or configuration version");
    }
    if (settings.exportOutput.display != renderer::color::kExportDisplay ||
        (settings.exportOutput.view != renderer::color::kColorimetricView &&
         settings.exportOutput.view != renderer::color::kAcesOutputView)) {
        throw std::runtime_error(
            "This encoder output requires an SDR Rec.709 colorimetric or ACES output view"
        );
    }
    if (config.effectGraph && !config.effectGraph->nodes().empty() && !config.effectGraph->validate(&error)) {
        throw std::runtime_error(error);
    }
    renderer::color::ColorConfiguration color;
    for (const auto& track : plan.tracks) {
        for (const auto& item : track.clips) {
            const auto& clip = item.visualSnapshot;
            if (!validateClipAppearanceTracks(clip, &error)) {
                throw std::runtime_error("Invalid clip appearance: " + clip.id + ": " + error);
            }
            if (clip.transform.rotationX != 0.0 || clip.transform.rotationY != 0.0) {
                throw std::runtime_error("Unsupported clip perspective rotation: " + clip.id);
            }
            if (!parseBlendMode(clip.blendMode)) {
                throw std::runtime_error("Unsupported clip blend mode: " + clip.id);
            }
            grade::CompiledGrade compiled;
            if (!grade::GradeCompiler::compile(clip, 0, compiled, &error, {true}, &color, &plan.gradeLuts)) {
                throw std::runtime_error("Unsupported clip grade: " + error);
            }
        }
    }
}

void inspectCover(ResolvedExportTarget& target) {
    using namespace encoding_detail;
    const auto& bytes = target.settings.coverJpeg;
    if (bytes.empty() || bytes.size() > (16u << 20)) {
        return;
    }
    const auto* jpeg = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    if (!jpeg) {
        throw EncodingError("JPEG decoder unavailable");
    }
    CodecPtr context(avcodec_alloc_context3(jpeg));
    if (!context) {
        throw std::bad_alloc();
    }
    context->max_pixels = 4096 * 4096;
    context->err_recognition = AV_EF_EXPLODE;
    check(avcodec_open2(context.get(), jpeg, nullptr), "open JPEG decoder");
    auto input = packet();
    check(av_new_packet(input.get(), int(bytes.size())), "allocate JPEG packet");
    std::copy(bytes.begin(), bytes.end(), input->data);
    check(avcodec_send_packet(context.get(), input.get()), "read cover");
    auto decoded = frame();
    check(avcodec_receive_frame(context.get(), decoded.get()), "decode cover");
    target.coverWidth = decoded->width;
    target.coverHeight = decoded->height;
}

void capabilities(ResolvedExportTarget& r, PreflightReport& report) {
    const auto& s = r.settings;
    auto fail = [&](const char* field, const char* reason) {
        report.errors.push_back({field, reason, s.outputPath});
    };
    const auto* format = av_guess_format(s.container.c_str(), nullptr, nullptr);
    if (!format) {
        return fail("container", "Container unavailable");
    }
    if (!s.audio.empty() && (!avcodec_find_encoder_by_name("aac") ||
                             avformat_query_codec(format, AV_CODEC_ID_AAC, FF_COMPLIANCE_NORMAL) == 0)) {
        fail("audio", "AAC unavailable for this container");
    }
    report.pending.push_back({s.outputPath, "prepare", "Reserve target and open required codecs"});
    report.pending.push_back({s.outputPath, "write header", "Confirm stream time bases and output IO"});
    if (!s.video) {
        return;
    }
    report.pending.push_back(
        {s.outputPath, "render", "Confirm source color metadata and exact frame availability"}
    );
    bool hevc = s.videoCodec == ExportVideoCodec::H265;
    if (avformat_query_codec(format, hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264, FF_COMPLIANCE_NORMAL) == 0) {
        fail("video", "Video codec incompatible with container");
    }
    if (s.backend != EncoderBackend::Software) {
        for (const auto& [backend, suffix] :
             {std::pair{EncoderBackend::NVENC, "nvenc"},
              {EncoderBackend::AMF, "amf"},
              {EncoderBackend::QSV, "qsv"}}) {
            if (s.backend != EncoderBackend::Auto && s.backend != backend) {
                continue;
            }
            const auto name = std::string(hevc ? "hevc_" : "h264_") + suffix;
            // Never reinterpret CRF as a hardware QP or CQ value.
            if (s.bitRate && avcodec_find_encoder_by_name(name.c_str())) {
                const auto devices = encoding_detail::encoderDevices(name);
                for (auto id : devices) {
                    if (!s.adapterLuid || *s.adapterLuid == id) {
                        r.candidates.push_back({name, id});
                    }
                }
                if (devices.empty() && s.backend != EncoderBackend::Auto) {
                    report.warnings.push_back(name + " has no compatible adapter");
                }
            } else if (s.backend != EncoderBackend::Auto) {
                report.warnings.push_back(
                    name + (s.bitRate ? " not registered" : " cannot guarantee software CRF")
                );
            }
        }
    }
    const auto software = hevc ? "libx265" : "libx264";
    if ((s.backend == EncoderBackend::Software || s.backend == EncoderBackend::Auto ||
         s.allowSoftwareFallback) &&
        !s.adapterLuid && avcodec_find_encoder_by_name(software)) {
        r.candidates.push_back({software});
    }
    if (r.candidates.empty()) {
        fail("backend", "No permitted encoder supports the requested rate control and codec");
    }
    if (r.candidates.empty()) {
        return;
    }
    r.transfer = r.candidates.front().name.ends_with("_nvenc") ? "Vulkan NV12 -> CUDA NT handle -> NVENC"
                 : r.candidates.front().name.ends_with("_amf")
                     ? "Vulkan NV12 -> NT shared AMF Vulkan surface"
                     : "libplacebo BT.709 limited 4:2:0 -> CPU download";
}
} // namespace

void verifyMediaVersions(const ExportSessionConfig& config) {
    const auto& out = config.output;
    const auto start = out.range.begin, end = out.range.end.value_or(config.plan.frameCount);
    const bool video = std::ranges::any_of(out.targets, &ExportTarget::video);
    std::set<std::string> buses;
    for (const auto& target : out.targets) {
        for (const auto& audio : target.audio) {
            buses.insert(audio.bus);
        }
    }
    for (const auto& track : config.plan.tracks) {
        for (const auto& clip : track.clips) {
            if (clip.startFrame >= end ||
                (clip.startFrame <= start && clip.durationFrames <= start - clip.startFrame)) {
                continue;
            }
            const bool sound = (buses.contains("main") || buses.contains("track:" + track.id)) &&
                               !track.muted && clip.audioSelection.mode != AudioSelection::Mode::Disabled &&
                               (!clip.resolvedAudio || !clip.resolvedAudio->empty());
            if (sound && !clip.audioSelectionError.empty()) {
                throw std::runtime_error(clip.id + ": " + clip.audioSelectionError);
            }
            if (!sound && !(video && track.type == ClipType::Video && !track.hidden)) {
                continue;
            }
            const auto version = media_source::localVersion(clip.sourcePath);
            if (!version || version != clip.fileVersion) {
                throw std::runtime_error(
                    "Missing or changed input media: " + clip.id + " " + clip.sourcePath
                );
            }
        }
    }
}

PreflightReport preflight(const ExportSessionConfig& config) {
    if (!config.preparationError.empty()) {
        PreflightReport report;
        report.errors.push_back({"plan", config.preparationError});
        return report;
    }
    auto report = resolveExport(config.plan, config.output);
    report.warnings = config.plan.warnings;
    auto check = [&](const char* field, auto action) {
        try {
            action();
        } catch (const std::exception& e) {
            report.errors.push_back({field, e.what()});
        }
    };
    if (report.resolved.bytesPerSlot) {
        check("appearance", [&] { inspectVideo(config); });
    }
    if (report.resolved.audioBytes) {
        check("audio", [&] {
            for (const auto& track : config.plan.tracks) {
                for (const auto& item : track.clips) {
                    const auto& c = item.visualSnapshot;
                    if (c.volumeTrack || (c.fadeInFrames && c.fadeInInterpolation != Interpolation::Linear) ||
                        (c.fadeOutFrames && c.fadeOutInterpolation != Interpolation::Linear)) {
                        throw std::runtime_error("Unsupported clip audio automation: " + c.id);
                    }
                }
            }
        });
    }
    check("media", [&] { verifyMediaVersions(config); });
    check("outputPath", [&] { checkOutputPaths(config); });
    for (auto& target : report.resolved.targets) {
        check("coverJpeg", [&] { inspectCover(target); });
        capabilities(target, report);
    }
    return report;
}
} // namespace heisenberg
