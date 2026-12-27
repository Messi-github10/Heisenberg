#include "AvformatConsumer.hpp"

#include <algorithm>
#include <chrono>

#include <Resources/Runtime/GpuRuntime.hpp>

#include <cstring>
#include <stdexcept>
extern "C" {
#include <libavcodec/packet.h>
}

namespace heisenberg {
AvformatConsumer::Sound::Sound(
    const ExportAudioStream& s,
    const ExportTimeline& clock,
    ExportStreamProgress& p
)
    : bus(s.bus), encoder(s.sampleRate, s.bitRate), stats(p), start(clock.sampleStart(s.sampleRate)) {
    stats.id = s.id;
    stats.total = clock.samples(s.sampleRate);
}

AvformatConsumer::AvformatConsumer(
    ResolvedExportTarget& t,
    const TimelineSettings& project,
    ExportTargetProgress& p,
    ExportResult& result,
    int pass,
    const std::string& statsPath
)
    : target_(t), progress_(p), result_(result), muxer_(t.settings.container) {
    const auto& s = t.settings;
    p.path = s.outputPath;
    for (const auto& [key, value] : s.metadata) {
        muxer_.setMetadata(key, value);
    }
    if (s.video) {
        VideoEncoderSettings v;
        v.width = *s.width;
        v.height = *s.height;
        v.frameRate = t.timeline.rate().toAVRational();
        v.sampleAspect = project.sampleAspect().toAVRational();
        v.codec =
            s.videoCodec == ExportVideoCodec::H264 ? VideoEncodingCodec::H264 : VideoEncodingCodec::H265;
        v.crf = s.crf.value_or(-1);
        v.preset = s.preset;
        v.bitRate = s.bitRate;
        v.maxBitRate = s.maxBitRate;
        v.gop = s.gop;
        v.bFrames = s.bFrames;
        v.threads = s.threads;
        v.pass = pass;
        v.statsPath = statsPath;
        analysis_ = pass == 1;
        // Candidate changes are confined to preparation, before registration.
        if (auto adapter = renderer::renderAdapterId()) {
            const auto id = *adapter;
            t.renderLuid = id;
            if (s.backend == EncoderBackend::Auto) {
                std::stable_partition(t.candidates.begin(), t.candidates.end(), [id](const auto& candidate) {
                    return candidate.adapter == id;
                });
            }
        }
        for (const auto& candidate : t.candidates) {
            v.implementation = candidate.name;
            v.adapterLuid = candidate.adapter.value_or(0);
            const auto start = std::chrono::steady_clock::now();
            auto& attempt = t.attempts.emplace_back(EncoderAttempt{candidate, 0, {}});
            try {
                video_ = std::make_unique<VideoEncoder>(v);
                t.encoder = candidate.name;
                t.encoderLuid = candidate.adapter;
                t.transfer = candidate.name.ends_with("_nvenc") ? "Vulkan NV12 -> CUDA NT handle -> NVENC"
                             : candidate.name.ends_with("_amf")
                                 ? "Vulkan NV12 -> NT shared AMF Vulkan surface"
                                 : "libplacebo BT.709 limited 4:2:0 -> CPU download";
            } catch (const EncodingError& error) {
                attempt.error = error.what();
                result.warnings.push_back(candidate.name + ": " + error.what());
            }
            attempt.elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - start
            )
                                    .count();
            if (video_) {
                break;
            }
        }
        if (!video_) {
            throw EncodingError(result.warnings.empty() ? "No encoder available" : result.warnings.back());
        }
        videoIndex_ = muxer_.addStream(video_->codecParameters(), video_->timeBase());
        p.video = {"video", 0, t.timeline.frames()};
    }
    if (analysis_) {
        return;
    }
    projectTimeBase_ = av_inv_q(project.frameRate().toAVRational());
    p.audio.resize(s.audio.size());
    for (size_t i = 0; i < s.audio.size(); ++i) {
        const auto& spec = s.audio[i];
        auto sound = std::make_unique<Sound>(spec, t.timeline, p.audio[i]);
        sound->index = muxer_.addStream(sound->encoder.codecParameters(), sound->encoder.timeBase());
        muxer_.setMetadata("language", spec.language, sound->index);
        if (!spec.title.empty()) {
            muxer_.setMetadata("handler_name", spec.title, sound->index);
        }
        muxer_.setDefault(sound->index, spec.isDefault);
        audio_.push_back(std::move(sound));
    }
    if (!s.coverJpeg.empty()) {
        coverIndex_ = muxer_.addCover(t.coverWidth, t.coverHeight);
    }
    for (const auto& sub : s.subtitles) {
        const int index = muxer_.addTimedText(projectTimeBase_);
        muxer_.setMetadata("language", sub.language, index);
        if (!sub.title.empty()) {
            muxer_.setMetadata("handler_name", sub.title, index);
        }
        subtitles_.push_back({index});
    }
}

void AvformatConsumer::open(void* stagingHandle) {
    muxer_.open(stagingHandle);
    if (video_) {
        auto& p = progress_.video;
        p.index = videoIndex_;
        p.packetTimeBase = video_->timeBase();
        p.containerTimeBase = muxer_.streamTimeBase(videoIndex_);
    }
    for (auto& sound : audio_) {
        auto& p = sound->stats;
        p.index = sound->index;
        p.packetTimeBase = sound->encoder.timeBase();
        p.containerTimeBase = muxer_.streamTimeBase(sound->index);
    }
    if (coverIndex_ >= 0) {
        muxer_.writeCover(coverIndex_, target_.settings.coverJpeg);
    }
}

int64_t AvformatConsumer::nextFrame() const {
    return video_ && requested_ < target_.timeline.frames() ? target_.timeline.projectFrame(requested_)
                                                            : INT64_MAX;
}

Conversion AvformatConsumer::conversion() const {
    return {*target_.settings.width, *target_.settings.height, !target_.encoder.starts_with("libx")};
}

int64_t AvformatConsumer::reserve(int64_t frame) {
    while (nextFrame() == frame) {
        ++requested_;
    }
    return requested_;
}

void AvformatConsumer::write(EncodedPackets packets, int stream, ExportStreamProgress& stats) {
    stats.packets += packets.size();
    if (analysis_) {
        return;
    }
    for (const auto& packet : packets) {
        result_.stage = "write packet";
        muxer_.write(packet, stream);
        ++stats.written;
        stats.bytes += packet.native()->size;
        stats.lastDts = packet.native()->dts;
    }
}

void AvformatConsumer::video(const AVFrame& frame, int64_t end) {
    auto& stats = progress_.video;
    while (stats.accepted < end) {
        result_.stage = "encode video";
        auto packets = video_->encodePrepared(frame, stats.accepted);
        ++stats.accepted;
        write(std::move(packets), videoIndex_, stats);
    }
}

void AvformatConsumer::append(Sound& sound, const AudioFrame& pcm) {
    auto& p = sound.stats;
    const auto begin = sound.start + p.accepted;
    if (p.accepted == p.total) {
        return;
    }
    if (!pcm.hasPosition() || pcm.position() > begin) {
        throw EncodingError("Non-contiguous resampled audio");
    }
    const auto offset = begin - pcm.position();
    if (offset >= pcm.samples()) {
        return; // phase alignment pre-roll
    }
    const int n = int(std::min(p.total - p.accepted, pcm.samples() - offset));
    result_.stage = "encode audio";
    auto packets = sound.encoder.encode(pcm.channelRo(0) + offset, pcm.channelRo(1) + offset, n);
    p.accepted += n;
    write(std::move(packets), sound.index, p);
}

void AvformatConsumer::subtitles(int64_t frame) {
    for (size_t i = 0; i < subtitles_.size(); ++i) {
        auto& stream = subtitles_[i];
        const auto& cues = target_.settings.subtitles[i].cues;
        while (stream.next < cues.size() && cues[stream.next].begin <= frame) {
            const auto& cue = cues[stream.next];
            result_.stage = "write subtitle";
            muxer_.writeTimedText(stream.index, cue.text, cue.begin, cue.end, projectTimeBase_);
            ++stream.next;
        }
    }
}

void AvformatConsumer::audio(const std::string& bus, const AudioFrame& pcm) {
    for (auto& a : audio_) {
        if (a->bus != bus) {
            continue;
        }
        const int rate = a->encoder.timeBase().den;
        if (rate == pcm.spec().sampleRate) {
            append(*a, pcm);
        } else {
            auto converted = a->resampler.convert(pcm, {rate, 2, ChannelLayout::Stereo});
            if (a->resampler.failed()) {
                throw EncodingError("Audio resampling failed");
            }
            if (converted) {
                append(*a, *converted);
            }
        }
    }
}

void AvformatConsumer::endInput() {
    subtitles(INT64_MAX);
    if (progress_.video.accepted != progress_.video.total) {
        throw EncodingError("Incomplete video input");
    }
    for (auto& a : audio_) {
        while (auto tail = a->resampler.drain()) {
            append(*a, *tail);
        }
        if (a->resampler.failed() || a->encoder.samplesSubmitted() != a->stats.total) {
            throw EncodingError("Incomplete audio input for " + a->stats.id);
        }
    }
}

void AvformatConsumer::drain() {
    for (auto& a : audio_) {
        result_.stage = "drain audio";
        write(a->encoder.drain(), a->index, a->stats);
        muxer_.setStreamDuration(a->index, a->stats.total, a->encoder.timeBase());
    }
    if (video_) {
        result_.stage = "drain video";
        write(video_->drain(), videoIndex_, progress_.video);
        if (!analysis_) {
            muxer_.setStreamDuration(videoIndex_, progress_.video.total, video_->timeBase());
        }
    }
}

void AvformatConsumer::finish() {
    muxer_.finish();
}
} // namespace heisenberg
