#pragma once

#include <Common/AudioFrame.hpp>
#include <Common/AudioSelection.hpp>
#include <Common/VideoFrame.hpp>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>
extern "C" {
#include <libavutil/mathematics.h>
}

namespace heisenberg::media_source {

enum class Status { Succeeded, Cancelled, End, Failure };
enum class Reason {
    None,
    Open,
    MissingStream,
    Seek,
    Unreachable,
    Read,
    Decode,
    Timestamp,
    Resource,
    Backend
};
enum class Backend { Pending, Software, D3D11VA };
enum class Delivery { Pending, SystemMemory, D3D11Texture };
enum class DurationSource { Unknown, Container, Stream };

struct Context {
    uint64_t generation = 0;
    std::function<bool()> cancelled;
    // In source seconds at the media boundary, timeline seconds at the executor.
    double scrubTolerance = 0;
    double earliestPicture = 0;

    bool stopped() const noexcept {
        try {
            return cancelled && cancelled();
        } catch (...) {
            return true;
        }
    }
};

template <class T> struct MediaResult {
    Status status = Status::Succeeded;
    T value{};
    std::string error;
    Reason reason = Reason::None;
    int code = 0;

    explicit operator bool() const {
        return status == Status::Succeeded;
    }
};

struct MediaTime {
    int64_t ticks = 0;
    Rational base{1, 1};

    double seconds() const {
        return ticks * base.toDouble();
    }

    bool operator<(MediaTime other) const {
        return av_compare_ts(ticks, base.toAVRational(), other.ticks, other.base.toAVRational()) < 0;
    }
};

struct VideoSample {
    std::shared_ptr<VideoFrame> frame;
    MediaTime begin, end;
    bool approximate = false;

    bool covers(MediaTime t) const {
        return frame && !(t < begin) && t < end;
    }
};

struct AudioSlice {
    int stream = -1;
    std::shared_ptr<const AudioFrame> pcm;
    // Half-open source sample intervals, excluding known silence.
    std::vector<std::pair<int64_t, int64_t>> valid;
    int channels = 0; // Preserved even when this stream is silent for the whole request.
    uint64_t channelMask = 0;
    std::vector<std::pair<int64_t, int64_t>> gaps;
};

using AudioSamples = std::vector<AudioSlice>;

struct SourceConfig {
    std::string path;
    std::string asset;
    uint64_t version = 0;
    AudioSpec audio;
    bool hardware = false;
    bool allowFallback = true;
    bool sharedInput = false;
    size_t historyFrames = 0;
    AudioSelection audioSelection;
    bool prefetch = false;
    bool skipNonReference = false;
    std::optional<std::vector<AudioStreamInfo>> resolvedAudio;
    uint64_t deviceGeneration = 0;
    size_t maxQueuedPackets = 1024;
    // Some protocols can seek locally but cannot be reopened independently.
    bool forwardOnly = false;
    uint64_t fileVersion = 0;
    bool operator==(const SourceConfig&) const = default;
};

inline bool sameVideoInput(const SourceConfig& a, const SourceConfig& b) {
    if (!a.version || !b.version || a.sharedInput || b.sharedInput || a.forwardOnly || b.forwardOnly) {
        return a == b;
    }
    return a.path == b.path && a.asset == b.asset && a.version == b.version &&
           a.fileVersion == b.fileVersion && a.hardware == b.hardware && a.allowFallback == b.allowFallback &&
           a.deviceGeneration == b.deviceGeneration && a.historyFrames == b.historyFrames &&
           a.prefetch == b.prefetch && a.skipNonReference == b.skipNonReference;
}

struct SourceInfo {
    std::optional<double> duration;
    bool seekable = false;
    bool sharedInput = false;
    int width = 0, height = 0, videoStream = -1;
    Rational rate{24, 1};
    std::vector<int> audioStreams;
    std::vector<AudioStreamInfo> selectedAudio;
    std::optional<MediaTime> origin;
    uint64_t deviceGeneration = 0;
    uint64_t adapter = 0;
    Backend backend = Backend::Pending;
    Delivery delivery = Delivery::Pending;
    DurationSource durationSource = DurationSource::Unknown;
    std::string fallback;
};

struct AudioCursor {
    int stream = -1;
    std::optional<int64_t> input, output, delivered;
    int64_t discardedBefore = INT64_MIN;
    bool drained = false;
};

struct SourceState {
    std::optional<MediaTime> current, frontier, delivered;
    bool videoDrained = false;
    std::vector<AudioCursor> audio;
};

struct Statistics {
    uint64_t audioReusedSamples = 0, audioOriginReplays = 0, audioLocalSeeks = 0;
    uint64_t packetWaitNs = 0;
    uint64_t pressureRelief = 0, packetStalls = 0;
    uint64_t approximate = 0, skipPackets = 0, retries = 0;
    size_t peakPacketBytes = 0;
    uint64_t prefetched = 0;
    uint64_t opens = 0, reopens = 0, seeks = 0, flushes = 0, reads = 0;
    uint64_t videoFrames = 0, audioFrames = 0, videoHits = 0, fallbacks = 0;

    Statistics& operator+=(const Statistics& s) {
        audioReusedSamples += s.audioReusedSamples;
        audioOriginReplays += s.audioOriginReplays;
        audioLocalSeeks += s.audioLocalSeeks;
        packetWaitNs += s.packetWaitNs;
        pressureRelief += s.pressureRelief;
        packetStalls += s.packetStalls;
        approximate += s.approximate;
        skipPackets += s.skipPackets;
        retries += s.retries;
        peakPacketBytes = std::max(peakPacketBytes, s.peakPacketBytes);
        prefetched += s.prefetched;
        opens += s.opens;
        reopens += s.reopens;
        seeks += s.seeks;
        flushes += s.flushes;
        reads += s.reads;
        videoFrames += s.videoFrames;
        audioFrames += s.audioFrames;
        videoHits += s.videoHits;
        fallbacks += s.fallbacks;
        return *this;
    }
};

} // namespace heisenberg::media_source
