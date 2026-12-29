#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>
#include "ExportPreflight.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <numeric>
#include <stdexcept>

namespace heisenberg {
namespace {
std::string containerOf(const std::string& path) {
    const auto dot = path.find_last_of('.');
    const auto separator = path.find_last_of("/\\");
    if (separator != std::string::npos && dot < separator) {
        return {};
    }
    if (dot == std::string::npos) {
        return {};
    }
    auto extension = path.substr(dot + 1);
    for (auto& c : extension) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return extension == "m4a" ? "mp4" : extension;
}

uint64_t imageBytes(int w, int h, int bytes) {
    return ((uint64_t(w) * bytes + 63) & ~63ull) * ((h + 31) & ~31);
}
} // namespace

PreflightReport resolveExport(const CompositionPlan& plan, const ExportConfiguration& config) {
    PreflightReport report;
    auto& result = report.resolved;
    std::string error;
    if (!plan.settings.valid(&error)) {
        report.errors.push_back({"project", error});
    }
    if (plan.frameCount <= 0) {
        report.errors.push_back({"range", "The active timeline is empty"});
    }
    if (config.targets.empty()) {
        report.errors.push_back({"targets", "No export target"});
    }
    if (!report.ok()) {
        return report;
    }
    for (auto t : config.targets) {
        auto fail = [&](std::string field, std::string message, std::string stream = {}) {
            report.errors.push_back({field, message, t.outputPath, stream});
        };
        if (t.twoPass != config.targets.front().twoPass ||
            (t.twoPass && (!t.video || !t.bitRate || t.videoCodec != ExportVideoCodec::H264 ||
                           t.backend != EncoderBackend::Software))) {
            fail("twoPass", "Two-pass groups require software H.264 target bit rates on every target");
        }
        if (!t.coverJpeg.empty()) {
            if (t.coverJpeg.size() > (16u << 20)) {
                fail("coverJpeg", "JPEG cover exceeds 16 MiB");
            }
            result.auxiliaryBytes += t.coverJpeg.size();
        }
        if (!t.video && t.audio.empty()) {
            fail("streams", "No output streams enabled");
        }
        static const std::set<std::string> metadataKeys{"title",       "artist",  "album",     "album_artist",
                                                        "comment",     "genre",   "copyright", "date",
                                                        "description", "composer"};
        for (const auto& [key, value] : t.metadata) {
            if (!metadataKeys.contains(key) || value.find('\0') != std::string::npos) {
                fail("metadata." + key, "Invalid or unsupported output metadata");
            }
        }
        if (t.outputPath.empty()) {
            fail("outputPath", "Export output path is empty");
        }
        const auto inferred = containerOf(t.outputPath);
        bool explicitFormat = !t.container.empty();
        if (!explicitFormat) {
            t.container = inferred;
        }
        if (t.container != "mp4" && t.container != "mov") {
            fail("container", "Unsupported export container");
        }
        if (!t.coverJpeg.empty() && t.container != "mp4") {
            fail("coverJpeg", "Cover art requires MP4");
        }
        if (!inferred.empty() && t.container != inferred) {
            fail("container", "Container conflicts with output extension");
        }
        if (t.video && t.outputPath.size() >= 4) {
            auto suffix = t.outputPath.substr(t.outputPath.size() - 4);
            for (auto& c : suffix) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (suffix == ".m4a") {
                fail("video", "M4A requires audio-only output");
            }
        }
        try {
            ExportTimeline clock(
                plan.frameCount, plan.settings.frameRate(), config.range, t.video ? t.frameRate : std::nullopt
            );
            ResolvedExportTarget resolved{t, clock};
            auto& s = resolved.settings;
            auto& origin = resolved.origins;
            origin["container"] = explicitFormat ? "user" : "extension";
            if (t.video) {
                if (clock.partialLastFrame()) {
                    fail("frameRate", "Selected interval requires a partial final video frame");
                }
                if (t.presetVersion != 1 ||
                    (t.exportPreset != "project" && t.exportPreset != "1080p" && t.exportPreset != "720p")) {
                    fail("exportPreset", "Unknown export preset or version");
                }
                if (auto why = t.delivery.error(); !why.empty()) {
                    fail("video.metadata", why);
                }
                if (t.preserveAlpha || t.bitDepth != (t.delivery.hdr() ? 10 : 8)) {
                    fail("video.format", "Expected opaque 8-bit SDR or 10-bit HDR 4:2:0");
                }
                if (t.delivery.hdr()) {
                    if (t.videoCodec != ExportVideoCodec::H265) {
                        fail("videoCodec", "HDR requires HEVC Main10");
                    }
                    if (!renderer::color::videoOutput(plan.colorSettings, false).video.enabled) {
                        fail("video.color", "Choose managed video color settings before exporting HDR");
                    }
                }
                if (t.inheritProjectSize && (t.width || t.height)) {
                    fail("size", "Conflicting project and explicit dimensions");
                }
                const bool project = t.inheritProjectSize || t.exportPreset == "project";
                const bool hd = t.exportPreset == "1080p";
                origin["width"] = t.width ? "user" : project ? "project" : "preset";
                origin["height"] = t.height ? "user" : project ? "project" : "preset";
                origin["frameRate"] = t.frameRate ? "user" : "project";
                s.frameRate = clock.rate();
                s.width = t.width.value_or(project ? plan.settings.width() : hd ? 1920 : 1280);
                s.height = t.height.value_or(project ? plan.settings.height() : hd ? 1080 : 720);
                const int w = *s.width, h = *s.height;
                if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || (w & 1) || (h & 1)) {
                    fail("size", "YUV420 output requires positive even width and height up to 16384");
                } else {
                    result.gpuBytesPerSlot = imageBytes(plan.settings.width(), plan.settings.height(), 8);
                    if (!result.bytesPerSlot) {
                        result.bytesPerSlot = imageBytes(plan.settings.width(), plan.settings.height(), 16) +
                                              imageBytes(plan.settings.width(), plan.settings.height(), 8);
                    }
                    result.bytesPerSlot += imageBytes(w, h, t.delivery.hdr() ? 2 : 1) +
                                           2 * imageBytes(w / 2, h / 2, t.delivery.hdr() ? 2 : 1) + 4096;
                }
                if (t.crf && (*t.crf < 0 || *t.crf > 51)) {
                    fail("crf", "CRF must be between 0 and 51");
                }
                if (t.bitRate < 0 || (t.bitRate && t.crf) ||
                    (t.maxBitRate && (t.bitRate <= 0 || t.maxBitRate < t.bitRate))) {
                    fail("bitRate", "Invalid or conflicting rate control options");
                }
                if (!s.bitRate && !s.crf) {
                    s.crf = t.videoCodec == ExportVideoCodec::H264 ? 20 : 24;
                }
                if (t.gop < 0 || t.bFrames < 0 || t.bFrames > 16 || t.threads < 0 || t.threads > 256) {
                    fail("gop", "Invalid GOP, B-frame or thread setting");
                }
                if (t.videoCodec != ExportVideoCodec::H264 && t.videoCodec != ExportVideoCodec::H265) {
                    fail("videoCodec", "Unknown video codec");
                }
                static const std::set<std::string> speeds{"ultrafast", "superfast", "veryfast", "faster",
                                                          "fast",      "medium",    "slow",     "slower",
                                                          "veryslow",  "placebo"};
                if (!speeds.contains(t.preset)) {
                    fail("preset", "Unknown encoder speed preset");
                }
            }
            std::set<std::string> ids;
            if (s.video) {
                ids.insert("video");
            }
            for (auto& sub : s.subtitles) {
                if (sub.id.empty() || !ids.insert(sub.id).second || sub.language.size() != 3) {
                    fail("subtitle", "Invalid subtitle id or language", sub.id);
                }
                int64_t previous = 0;
                for (auto& cue : sub.cues) {
                    if (cue.begin < 0 || cue.end < 0) {
                        fail("subtitles.cues", "Negative subtitle position", sub.id);
                        continue;
                    }
                    if (cue.begin < previous || cue.end <= cue.begin || cue.text.empty() ||
                        cue.text.size() > 65535 || cue.text.find('\0') != std::string::npos) {
                        fail("subtitles.cues", "Invalid or overlapping subtitle cue", sub.id);
                    }
                    previous = cue.end;
                    cue.begin = std::max(cue.begin, clock.begin()) - clock.begin();
                    cue.end = std::min(cue.end, clock.end()) - clock.begin();
                }
                std::erase_if(sub.cues, [](const auto& cue) { return cue.begin >= cue.end; });
                if (sub.cues.empty()) {
                    fail("subtitles.cues", "No subtitle cue in selection", sub.id);
                }
            }
            bool hasDefault = false;
            for (auto& a : t.audio) {
                if (a.id.empty() || !ids.insert(a.id).second) {
                    fail("audio.id", "Invalid or duplicate stream id", a.id);
                }
                if (a.bus != "main" && (!a.bus.starts_with("track:") ||
                                        std::ranges::none_of(plan.tracks, [&](const auto& track) {
                                            return !track.muted && track.id == a.bus.substr(6);
                                        }))) {
                    fail("audio.bus", "Unknown or muted mix bus", a.id);
                }
                if (a.language.size() != 3) {
                    fail("audio.language", "Expected three-letter language code", a.id);
                }
                if (a.isDefault && hasDefault) {
                    fail("audio.default", "Multiple default audio streams", a.id);
                }
                hasDefault |= a.isDefault;
                if ((a.sampleRate != 44100 && a.sampleRate != 48000) || a.bitRate < 8000 ||
                    a.bitRate > 512000) {
                    fail("audio.format", "Unsupported AAC sample rate or bit rate", a.id);
                } else if (clock.samples(a.sampleRate) <= 0) {
                    fail("audio.range", "Empty AAC sample range", a.id);
                }
                result.audioBytes += 256 * 1024; // PCM, filter output and bounded stereo FIFO
            }
            if (!t.audio.empty()) {
                const auto spec = plan.settings.audioSpec();
                if ((spec.sampleRate != 44100 && spec.sampleRate != 48000) || spec.channels != 2 ||
                    (spec.layout != ChannelLayout::Stereo && spec.layout != ChannelLayout::Auto) ||
                    (spec.channelMask && spec.channelMask != 3)) {
                    fail("audio.mix", "A 44.1 or 48 kHz stereo mix is required");
                }
                clock.samples(spec.sampleRate);
            }
            int64_t timescale = s.video ? clock.rate().numerator() : 1;
            auto includeScale = [&](int factor) {
                if (timescale > INT_MAX || factor <= 0) {
                    return;
                }
                timescale = std::lcm(timescale, int64_t(factor));
                if (timescale > INT_MAX) {
                    fail("timeBase", "Container cannot retain precise stream times");
                }
            };
            for (const auto& a : s.audio) {
                includeScale(a.sampleRate);
            }
            if (!s.subtitles.empty()) {
                includeScale(plan.settings.frameRate().numerator());
            }
            result.targets.push_back(std::move(resolved));
        } catch (const std::exception& e) {
            fail("range", e.what());
        }
    }
    const auto fixedBytes = result.audioBytes + result.auxiliaryBytes;
    if (fixedBytes <= config.queueBytes && result.bytesPerSlot) {
        result.window = std::min<size_t>(
            config.maxFramesInFlight, (config.queueBytes - fixedBytes) / result.bytesPerSlot
        );
    }
    if (result.gpuBytesPerSlot) {
        result.window = std::min<size_t>(result.window, config.gpuFrameBytes / result.gpuBytesPerSlot);
    }
    if (fixedBytes > config.queueBytes || (result.bytesPerSlot && !result.window)) {
        report.errors.push_back({"queueBytes", "Export queue cannot hold the minimum working set"});
    }
    return report;
}
} // namespace heisenberg
