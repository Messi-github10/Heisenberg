#include "DecoderSession.hpp"

#include <Media/Decoder/D3D11Decoder.hpp>

#include "AudioStreamState.hpp"
#include "MediaSourceFactory.hpp"
#include "KeyframeIndex.hpp"
#include "SeekPolicy.hpp"

#include <Utiles/Logger/Logger.hpp>

#include <algorithm>
#include <chrono>

#include <Common/Packet.hpp>

#include <filesystem>
#include <numeric>
#include <string_view>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace heisenberg::media_source {
namespace {
using decoder::DecoderBackend;
using demuxer::ReadStatus;

struct Error {
    Reason reason;
    std::string message;
    int code = 0;
};

[[noreturn]] void fail(Reason reason, std::string message, int code = 0) {
    if (code < 0) {
        char text[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(code, text, sizeof(text));
        message += std::string(" (") + text + ")";
    }
    throw Error{reason, std::move(message), code};
}

void check(const Context& context) {
    if (context.stopped()) {
        fail(Reason::None, {}, AVERROR_EXIT);
    }
}

template <class T> MediaResult<T> failure(const Error& e, const Context& context) {
    if (e.code == AVERROR_EXIT || context.stopped()) {
        return {Status::Cancelled};
    }
    return {Status::Failure, {}, e.message, e.reason, e.code};
}

// An MP4 sync sample can be a recovery point in an open GOP. For AVC
// length-prefixed samples, distinguish an IDR slice from an ordinary I slice
// before the decoder sees a packet that depends on missing references.
bool openGopStart(const CodecParams& codec, const Packet& packet) {
    if (codec.codecId != CodecParams::H264 || codec.extradataSize() < 5 || codec.extradata()[0] != 1 ||
        packet.corrupt) {
        return false;
    }
    const unsigned lengthBytes = 1 + (codec.extradata()[4] & 3);
    const auto* bytes = packet.data();
    size_t remaining = packet.size();
    while (remaining > lengthBytes) {
        uint32_t length = 0;
        for (unsigned i = 0; i < lengthBytes; ++i) {
            length = (length << 8) | *bytes++;
        }
        remaining -= lengthBytes;
        if (!length || length > remaining) {
            return false;
        }
        const auto type = *bytes & 31;
        if (type == 5) {
            return false;
        }
        if (type >= 1 && type <= 4) {
            return true;
        }
        bytes += length;
        remaining -= length;
    }
    return false;
}

MediaTime timestamp(const VideoFrame& frame) {
    return {frame.pts(), frame.timeBase()};
}
} // namespace

std::unique_ptr<IMediaSource> createMediaSource() {
    return std::make_unique<DecoderSession>();
}

std::unique_ptr<PacketReader> DecoderSession::openReader(const Context& context) {
    check(context);
    auto result = std::make_unique<PacketReader>();
    result->limitPackets(config_.maxQueuedPackets);
    if (!result->handle.grow(1)) {
        fail(Reason::Resource, "Global media input limit");
    }
    InterruptScope interrupt(*result, context);
    const auto version = localVersion(config_.path);
    if ((config_.fileVersion && config_.fileVersion != version) ||
        (observedVersion_ && version != observedVersion_)) {
        fail(Reason::Open, "Source changed while the session was open: " + config_.path);
    }
    observedVersion_ = version;
    ++stats_.opens;
    int code = result->input.open(config_.path);
    if (code < 0) {
        fail(Reason::Open, "Failed to open file: " + config_.path, code);
    }
    check(context);
    if (version && version != localVersion(config_.path)) {
        fail(Reason::Open, "Source changed while opening: " + config_.path);
    }
    const auto& streams = result->input.streams();
    if (!streams_.empty() &&
        !std::equal(
            streams.begin(), streams.end(), streams_.begin(), streams_.end(),
            [](const Stream& a, const Stream& b) {
                return a.index == b.index && a.codec.nativeCodecId == b.codec.nativeCodecId &&
                       a.originTime == b.originTime && a.codec.timeBase == b.codec.timeBase &&
                       a.codec.audio.channelMask == b.codec.audio.channelMask &&
                       a.codec.width() == b.codec.width() && a.codec.height() == b.codec.height() &&
                       a.codec.channels() == b.codec.channels() &&
                       a.codec.sampleRate() == b.codec.sampleRate();
            }
        )) {
        fail(Reason::Open, "Changed media streams: " + config_.path);
    }
    return result;
}

const Stream& DecoderSession::stream(int index) const {
    for (const auto& s : streams_) {
        if (s.index == index) {
            return s;
        }
    }
    fail(Reason::MissingStream, "Unknown stream " + std::to_string(index));
}

MediaResult<SourceInfo> DecoderSession::open(const SourceConfig& config, const Context& context) {
    close();
    config_ = config;
    auto policy = resource::applicationResources().config().decode.policy;
    if (policy == resource::Policy::Software) {
        config_.hardware = false;
    }
    if (policy == resource::Policy::Require) {
        config_.allowFallback = false;
    }
    stats_ = {};
    try {
        if (!session_.grow(1)) {
            fail(Reason::Resource, "Global decoder session limit");
        }
        initial_ = openReader(context);
        auto& input = initial_->input;
        streams_ = input.streams();
        if (input.duration() >= 0) {
            info_.duration = input.duration();
            info_.durationSource = DurationSource::Container;
            for (const auto& s : streams_) {
                if (!s.durationKnown || s.attachedPicture || s.duration <= 0) {
                    continue;
                }
                const auto duration = (static_cast<double>(s.startTime) - s.originTime + s.duration) *
                                      s.codec.timeBase.toDouble();
                if (std::abs(duration - *info_.duration) < 1e-6) {
                    info_.durationSource = DurationSource::Stream;
                }
            }
        }
        info_.seekable = input.seekable() && !config.forwardOnly;
        std::error_code ec;
        info_.sharedInput = config.sharedInput || !info_.seekable ||
                            !std::filesystem::is_regular_file(std::filesystem::u8path(config.path), ec);
        for (const auto& s : streams_) {
            if (s.originKnown && !info_.origin) {
                info_.origin = MediaTime{s.originTime, s.codec.timeBase};
            }
            if (s.isVideo() && !s.attachedPicture && info_.videoStream < 0 &&
                avcodec_find_decoder(static_cast<AVCodecID>(s.codec.nativeCodecId))) {
                info_.videoStream = s.index;
                info_.width = s.codec.width();
                info_.height = s.codec.height();
                if (s.codec.fpsNum() > 0 && s.codec.fpsDen() > 0) {
                    info_.rate = s.codec.video.spec.frameRate;
                }
            }
        }
        auto selected = resolveAudio(describeAudio(streams_), config.audioSelection, config.audio.channels);
        if (!selected) {
            fail(selected.reason, selected.error);
        }
        if (config.resolvedAudio && *config.resolvedAudio != selected.value) {
            fail(Reason::MissingStream, "Selected audio stream metadata changed");
        }
        info_.selectedAudio = std::move(selected.value);
        for (const auto& audio : info_.selectedAudio) {
            info_.audioStreams.push_back(audio.index);
        }
        if (info_.videoStream < 0 && info_.audioStreams.empty()) {
            fail(Reason::MissingStream, "No usable streams: " + config.path);
        }
        return {Status::Succeeded, info_};
    } catch (const Error& e) {
        close();
        return failure<SourceInfo>(e, context);
    }
}

void DecoderSession::invalidate(bool video) {
    if (video || info_.sharedInput) {
        videoInvalid_ = true;
    }
    if (!video || info_.sharedInput) {
        audioInvalid_ = true;
    }
}

void DecoderSession::reset() {
    video_.delivered.reset();
    invalidate(true);
    invalidate(false);
    video_.flush();
    video_.history = {};
    audio_.clear();
}

void DecoderSession::close() {
    lease_ = {};
    video_.decoder.close();
    video_.openGop = false;
    reset();
    initial_.reset();
    videoInput_.reset();
    audioInput_.reset();
    streams_.clear();
    session_.clear();
    observedVersion_ = 0;
    info_ = {};
    video_.delivered.reset();
    videoInvalid_ = audioInvalid_ = false;
}

PacketReader& DecoderSession::reader(bool video, const Context& context) {
    auto& input = (video || info_.sharedInput) ? videoInput_ : audioInput_;
    if (input && input->interrupted()) {
        invalidate(video);
    }
    if (video ? videoInvalid_ : audioInvalid_) {
        if (!info_.seekable) {
            fail(Reason::Unreachable, "Cannot restore interrupted live input");
        }
        if (input) {
            auto replacement = openReader(context);
            ++stats_.reopens;
            input = std::move(replacement);
        }
        if (video || info_.sharedInput) {
            video_.flush();
            videoInvalid_ = false;
        }
        if (!video || info_.sharedInput) {
            audio_.clear();
            audioInvalid_ = false;
        }
    }
    if (!input) {
        input = initial_ ? std::move(initial_) : openReader(context);
    }
    return *input;
}

void DecoderSession::openVideo(const Context& context) {
    if (video_.decoder.isOpen()) {
        if (video_.hardware) {
            const auto current = device_();
            if (!current.valid || current.generation != info_.deviceGeneration ||
                current.adapter != info_.adapter) {
                fail(Reason::Backend, "D3D11VA device removed or replaced", AVERROR_EXTERNAL);
            }
        }
        return;
    }
    const auto& selected = stream(info_.videoStream);
    video_.hardware = config_.hardware && info_.fallback.empty();
    if (video_.hardware) {
        const auto id = decoder::D3D11Decoder::supports(selected) ? device_() : VideoDeviceIdentity{};
        info_.deviceGeneration = id.generation;
        info_.adapter = id.adapter;
        const int code = id.valid && (!config_.deviceGeneration || config_.deviceGeneration == id.generation)
                             ? video_.decoder.open(selected, {DecoderBackend::D3D11, lease_})
                             : AVERROR_EXTERNAL;
        if (code >= 0) {
            return;
        }
        check(context);
        if (!config_.allowFallback) {
            fail(
                code == AVERROR(ENOBUFS) ? Reason::Resource : Reason::Backend,
                "D3D11VA initialization failed", code
            );
        }
        info_.fallback = "D3D11VA initialization failed (" + std::to_string(code) + ")";
        ++stats_.fallbacks;
        LOG_WARN(
            "DecoderSession: D3D11VA init failed for '{}' (code {}) — decoding in software", config_.path,
            code
        );
        video_.hardware = false;
    }
    const int code = video_.decoder.open(selected, {DecoderBackend::Software});
    if (code < 0) {
        fail(Reason::Backend, "Software video decoder failed", code);
    }
}

MediaFrame DecoderSession::nextPacket(PacketReader& reader, bool video, const Context& context) {
    for (;;) {
        auto packet = reader.next(video, info_, context, stats_);
        switch (packet.status) {
        case ReadStatus::Cancelled:
            fail(Reason::None, {}, AVERROR_EXIT);
        case ReadStatus::Failure:
            if (packet.error == AVERROR(EMSGSIZE)) {
                fail(Reason::Resource, "Packet exceeds input budget", packet.error);
            }
            if (packet.error == AVERROR(ENOBUFS)) {
                ++stats_.packetStalls;
                if (!info_.sharedInput || !relievePressure(reader, video, context)) {
                    fail(Reason::Resource, "Shared packet and decoded output limits reached", packet.error);
                }
                continue;
            }
            fail(Reason::Read, "Media read failed", packet.error);
        case ReadStatus::End:
            return MediaFrame::eof(context.generation);
        default:
            return std::move(packet.frame);
        }
    }
}

// Only consume already queued packets. Recursively reading the shared
// demuxer from this path could deadlock or reorder one of the streams.
bool DecoderSession::relievePressure(PacketReader& input, bool waitingForVideo, const Context& context) {
    bool progressed = false;
    do {
        check(context);
        if (waitingForVideo) {
            openAudio();
            for (const auto& [index, lane] : audio_) {
                if (!lane.cache.canBuffer(256 * 1024)) {
                    return progressed;
                }
            }
            auto packet = input.takeQueued(false, context.generation);
            if (!packet.isData()) {
                return progressed;
            }
            auto& lane = audio_.at(packet.metadata.streamIndex);
            feedAudio(lane, packet, lane.delivered.value_or(0), context);
        } else {
            if (info_.videoStream < 0 || video_.buffered.size() >= 32 ||
                video_.bufferedBytes.size() >= (64ull << 20)) {
                return progressed;
            }
            openVideo(context);
            auto packet = input.takeQueued(true, context.generation);
            if (!packet.isData()) {
                return progressed;
            }
            if (!video_.decoder.push(packet)) {
                fail(Reason::Decode, "Queued video packet rejected", video_.decoder.lastError());
            }
            while (auto frame = receiveVideo(context)) {
                size_t bytes = 0;
                for (const auto* buffer : frame->get()->buf) {
                    if (buffer) {
                        bytes += buffer->size;
                    }
                }
                if (!video_.bufferedBytes.grow(bytes)) {
                    invalidate(true);
                    fail(Reason::Resource, "Cannot preserve shared video output");
                }
                video_.buffered.push_back({std::move(frame), bytes});
            }
        }
        progressed = true;
        ++stats_.pressureRelief;
    } while (input.aboveLowWater());
    return true;
}

std::shared_ptr<VideoFrame> DecoderSession::receiveVideo(const Context& context) {
    auto& decoder = video_.decoder;
    auto item = decoder.pull(context.generation);
    if (decoder.lastError() == AVERROR(ENOBUFS)) {
        fail(Reason::Resource, "D3D11 surface limit", decoder.lastError());
    }
    if (decoder.lastError() < 0) {
        fail(Reason::Decode, "Video receive failed", decoder.lastError());
    }
    if (item.type == MediaFrameType::Eof) {
        video_.drained = true;
        return {};
    }
    if (auto frame = item.videoFrame()) {
        ++stats_.videoFrames;
        if (!frame->hasTimestamp()) {
            fail(Reason::Timestamp, "Missing presentation timestamp");
        }
        if (!frame->get()->data[0] || frame->get()->format < 0 || frame->get()->width <= 0 ||
            frame->get()->height <= 0 || video_.hardware != (frame->get()->format == AV_PIX_FMT_D3D11)) {
            fail(Reason::Backend, "Unexpected video output", AVERROR_EXTERNAL);
        }
        if (video_.hardware) {
            const auto id = device_();
            if (!id.valid || id.generation != info_.deviceGeneration || id.adapter != info_.adapter) {
                fail(Reason::Backend, "D3D11VA device changed during decode", AVERROR_EXTERNAL);
            }
        }
        info_.backend = video_.hardware ? Backend::D3D11VA : Backend::Software;
        info_.delivery = video_.hardware ? Delivery::D3D11Texture : Delivery::SystemMemory;
        return frame;
    }
    return {};
}

std::shared_ptr<VideoFrame> DecoderSession::pullVideo(PacketReader& input, const Context& context) {
    if (!video_.buffered.empty()) {
        auto item = std::move(video_.buffered.front());
        video_.buffered.pop_front();
        video_.bufferedBytes.release(item.bytes);
        return std::move(item.frame);
    }
    auto& decoder = video_.decoder;
    while (!video_.drained) {
        check(context);
        if (auto picture = receiveVideo(context)) {
            return picture;
        }
        if (video_.drained) {
            break;
        }
        if (video_.draining) {
            fail(Reason::Decode, "Video drain stalled");
        }
        auto packet = nextPacket(input, true, context);
        video_.draining = packet.type == MediaFrameType::Eof;
        if (video_.verifyLanding && !video_.draining &&
            openGopStart(stream(info_.videoStream).codec, *std::get<PacketPtr>(packet.payload))) {
            video_.openGop = true;
            video_.unsafeLanding = true;
            return {};
        }
        video_.verifyLanding = false;
        bool skip = false;
        if (video_.skipBefore && !video_.draining) {
            const auto& compressed = *std::get<PacketPtr>(packet.payload);
            skip = compressed.hasPts && compressed.hasDts && compressed.duration == video_.frameTicks &&
                   compressed.pts < *video_.skipBefore;
        }
        // Never re-enable on a later, reordered B picture.
        if (!skip) {
            video_.skipBefore.reset();
        } else {
            ++stats_.skipPackets;
        }
        if (!decoder.push(packet, skip)) {
            fail(Reason::Decode, "Video packet rejected", decoder.lastError());
        }
    }
    return {};
}

SourceState DecoderSession::state() const {
    SourceState snapshot;
    if (!videoInvalid_) {
        if (video_.current.frame) {
            snapshot.current = video_.current.begin;
        }
        if (video_.next) {
            snapshot.frontier = timestamp(*video_.next);
        } else if (video_.current.frame) {
            snapshot.frontier = video_.current.end;
        }
        snapshot.delivered = video_.delivered;
        snapshot.videoDrained = video_.drained;
    }
    if (!audioInvalid_) {
        for (const auto& [stream, lane] : audio_) {
            AudioCursor cursor{stream,         lane.expectedInput,   {},
                               lane.delivered, lane.cache.discarded, lane.drained};
            if (lane.cache.until != INT64_MIN) {
                cursor.output = lane.cache.until;
            }
            snapshot.audio.push_back(cursor);
        }
    }
    return snapshot;
}

bool DecoderSession::covers(MediaTime target) const {
    return !videoInvalid_ && (video_.current.covers(target) || video_.history.contains(target));
}

void DecoderSession::releasePicture() {
    video_.published.reset();
    if (info_.seekable && !config_.historyFrames) {
        video_.current = {};
    }
}

struct DecoderSession::Recovery {
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(2);
    int remaining = 2;
    std::string first;

    void consume(const Context& context, Statistics& stats, const std::string& reason) {
        check(context);
        if (first.empty()) {
            first = reason;
        }
        if (!remaining || Clock::now() >= deadline) {
            fail(Reason::Seek, first + " (recovery limit reached at " + reason + ")");
        }
        --remaining;
        ++stats.retries;
    }
};

VideoSample DecoderSession::select(
    PacketReader& input,
    MediaTime target,
    const Context& context,
    Recovery& recovery,
    std::optional<double> retryAt
) {
    const bool recover = retryAt.has_value();
    auto& v = video_;
    const auto& s = stream(info_.videoStream);
    auto cursor = v.next ? std::optional{timestamp(*v.next)} : std::nullopt;
    if (v.drained && v.current.frame) {
        cursor = v.current.end;
    }
    if (!info_.seekable && v.drained && !cursor) {
        return {};
    }
    // An explicit retry already has a landing point. Let seek() interrupt
    // any outstanding prefetch before touching the demuxer again.
    const auto window = recover ? KeyframeIndex{} : KeyframeIndex::query(input, s, target);
    const auto key = window.covered ? window.before : std::nullopt;
    const auto decision = planSeek(target, cursor, info_.seekable, key, info_.rate, v.hardware ? 12 : 6);
    const auto action = decision.action;
    if (action == SeekAction::Unreachable) {
        fail(Reason::Unreachable, "Cannot rewind live video");
    }
    bool jumped = recover || action == SeekAction::Seek || (v.drained && !v.current.frame && info_.seekable);
    if (info_.sharedInput && !info_.audioStreams.empty() && !recover && (!cursor || !(target < *cursor)) &&
        !v.drained) {
        jumped = false;
    }
    // Once a non-IDR landing has been observed, preserve a usable
    // forward cursor instead of discarding it for another speculative jump.
    if (v.openGop && !recover && cursor && !(target < *cursor) && !v.drained) {
        jumped = false;
    }
    if (jumped) {
        if (info_.sharedInput && !info_.audioStreams.empty()) {
            // Reconstruct priming and all sibling cursors from the same input.
            recovery.consume(context, stats_, "shared input rewind");
            invalidate(true);
            return {};
        }
        check(context);
        ++stats_.seeks;
        const auto at = retryAt.value_or(target.seconds());
        const int code = input.seek(at, s.index);
        if (code < 0) {
            if (at <= 0) {
                fail(Reason::Seek, "Video seek failed at origin", code);
            }
            recovery.consume(context, stats_, "seek to " + std::to_string(at));
            return select(input, target, context, recovery, 0.0);
        }
        v.flush();
        v.verifyLanding = at > 0;
        ++stats_.flushes;
    }
    const auto before = stats_.skipPackets;
    v.skipBefore.reset();
    if (jumped && !recover && decision.allowSkip && config_.skipNonReference && !v.hardware &&
        context.scrubTolerance == 0 && s.codec.codecId == CodecParams::H264 && s.originKnown) {
        const auto base = s.codec.timeBase.toAVRational();
        const auto period = info_.rate.flipped().toAVRational();
        const auto step = av_rescale_q(1, period, base);
        const auto goal = av_rescale_q_rnd(target.ticks, target.base.toAVRational(), base, AV_ROUND_DOWN);
        // Reserve the maximum H.264 reorder depth plus two whole pictures.
        // A non-integral cadence or unknown packet duration disables skipping.
        if (step > 0 && step <= INT_MAX && !av_compare_ts(step, base, 1, period) && goal > step * 18 &&
            s.originTime <= INT64_MAX - goal) {
            v.frameTicks = step;
            v.skipBefore = s.originTime + (goal - step * 18);
        }
    }
    if (!v.next) {
        v.next = pullVideo(input, context);
    }
    if (v.unsafeLanding) {
        // No trustworthy preceding IDR is known. Do not cache an interval
        // inferred from the pictures that happen to survive a broken start.
        recovery.consume(context, stats_, "open GOP recovery point");
        return select(input, target, context, recovery, 0.0);
    }
    if ((!v.next || target < timestamp(*v.next)) && jumped && retryAt.value_or(target.seconds()) > 0) {
        const double earlier = !recover && window.earlier ? window.earlier->seconds() : 0.0;
        recovery.consume(
            context, stats_,
            "target " + std::to_string(target.seconds()) + " landed at " +
                (v.next ? std::to_string(timestamp(*v.next).seconds()) : "EOF")
        );
        return select(input, target, context, recovery, earlier);
    }
    if (v.next && target < timestamp(*v.next)) {
        if (target < MediaTime{s.startTime - s.originTime, s.codec.timeBase}) {
            return {};
        }
        fail(Reason::Seek, "First decoded picture overshot target");
    }
    while (v.next) {
        auto frame = v.next;
        const auto start = timestamp(*frame);
        v.next = pullVideo(input, context);
        MediaTime end;
        if (v.next) {
            end = timestamp(*v.next);
        } else if (frame->duration() > 0 && frame->pts() <= INT64_MAX - frame->duration()) {
            end = {frame->pts() + frame->duration(), frame->timeBase()};
        } else if (s.durationKnown) {
            end = {s.startTime - s.originTime + s.duration, s.codec.timeBase};
        } else {
            fail(Reason::Timestamp, "Unknown final picture duration");
        }
        if (!(start < end)) {
            fail(Reason::Timestamp, "Non-increasing display timestamps");
        }
        v.current = {std::move(frame), start, end};
        if (context.scrubTolerance > 0) {
            v.history.observe(v.current);
        }
        if (v.current.covers(target)) {
            v.skipBefore.reset();
            if (stats_.skipPackets != before &&
                (start.base != end.base || start.ticks > INT64_MAX - v.frameTicks ||
                 start.ticks + v.frameTicks != end.ticks || v.current.frame->duration() != v.frameTicks)) {
                // The pair could straddle a skipped picture. Retry in full
                // before publishing a display interval or a cache entry.
                recovery.consume(context, stats_, "uncertain skipped interval");
                return select(input, target, context, recovery, 0.0);
            }
            v.history.insert(v.current, config_.historyFrames);
            return v.current;
        }
    }
    if (stats_.skipPackets != before) {
        recovery.consume(context, stats_, "end after skipped packets");
        return select(input, target, context, recovery, 0.0);
    }
    return {};
}

MediaResult<VideoSample> DecoderSession::videoFrame(MediaTime target, const Context& context) {
    if (context.stopped()) {
        return {Status::Cancelled};
    }
    if (target.ticks < 0 || target.base.numerator() <= 0 || target.base.denominator() <= 0) {
        return {Status::Failure, {}, "Invalid source time", Reason::Timestamp};
    }
    if (info_.videoStream < 0) {
        return {Status::End};
    }
    Recovery recovery;
    const auto initialSkipped = stats_.skipPackets;
    for (int attempt = 0; attempt < 3; ++attempt) {
        try {
            auto& input = reader(true, context);
            openVideo(context);
            input.prefetch = config_.prefetch && !info_.sharedInput;
            InterruptScope interrupt(input, context);
            auto sample = video_.current.covers(target) ? video_.current : video_.history.find(target);
            if (sample.frame) {
                ++stats_.videoHits;
            } else if (context.scrubTolerance > 0 && info_.seekable) {
                sample = video_.history.nearbyKey(target, context.scrubTolerance, context.earliestPicture);
            }
            if (!sample.frame) {
                sample = select(input, target, context, recovery);
                if (videoInvalid_) {
                    continue;
                }
            }
            check(context);
            if (!sample.frame) {
                const auto& video = stream(info_.videoStream);
                if (video_.drained && video.durationKnown && video.duration > 0 &&
                    target.seconds() + 1.0 / info_.rate.toDouble() <
                        (static_cast<double>(video.startTime) - video.originTime + video.duration) *
                            video.codec.timeBase.toDouble()) {
                    fail(
                        Reason::Decode,
                        "Video ended before declared duration at " + std::to_string(target.seconds())
                    );
                }
                return {Status::End};
            }
            // The compositor can edit native AVFrame metadata and software
            // pixels. Never let a delivered frame alias working decoder data.
            if (sample.frame == video_.current.frame) {
                auto clone = sample.frame->clone();
                if (!clone || (!clone->get()->hw_frames_ctx && av_frame_make_writable(clone->get()) < 0)) {
                    fail(Reason::Resource, "Cannot isolate decoded video frame");
                }
                sample.frame = std::move(clone);
            }
            sample.frame->bindSource(
                config_.version ? config_.version : config_.fileVersion, context.generation
            );
            video_.published = sample.frame;
            if (sample.approximate) {
                ++stats_.approximate;
                video_.delivered.reset();
            } else {
                video_.delivered = target;
            }
            return {Status::Succeeded, std::move(sample)};
        } catch (const Error& e) {
            // Cancellation at a clean packet boundary leaves the cursor
            // usable. Interrupted FFmpeg operations are isolated by reader().
            if (e.code == AVERROR_EXIT && stats_.skipPackets == initialSkipped && !video_.verifyLanding &&
                !video_.unsafeLanding) {
                return {Status::Cancelled};
            }
            if (e.reason != Reason::Unreachable &&
                (e.reason != Reason::Resource || (video_.hardware && e.code != AVERROR(ENOBUFS)) ||
                 video_.decoder.lastError() < 0)) {
                invalidate(true);
            }
            if (context.stopped() || e.code == AVERROR_EXIT) {
                return {Status::Cancelled};
            }
            if (e.code == AVERROR_EXTERNAL && video_.hardware) {
                video_.decoder.close();
                video_.history = {};
                video_.current = {};
                video_.next.reset();
                video_.published.reset();
                info_.backend = Backend::Pending;
                info_.delivery = Delivery::Pending;
            }
            if (recovery.remaining && Recovery::Clock::now() < recovery.deadline && info_.seekable &&
                video_.hardware && config_.allowFallback && info_.fallback.empty() &&
                (e.code == AVERROR_EXTERNAL ||
                 (e.code == AVERROR(ENOBUFS) && info_.backend == Backend::Pending) ||
                 (e.code == AVERROR(EIO) && e.reason == Reason::Decode))) {
                --recovery.remaining;
                ++stats_.retries;
                info_.fallback = e.message;
                ++stats_.fallbacks;
                LOG_WARN(
                    "DecoderSession: D3D11VA decode failed for '{}' ({}) — falling back to software",
                    config_.path, e.message
                );
                info_.backend = Backend::Pending;
                info_.delivery = Delivery::Pending;
                video_.decoder.close();
                video_.history = {};
                continue;
            }
            if (e.code == AVERROR_EXTERNAL && video_.hardware && !info_.seekable && config_.allowFallback) {
                return {
                    Status::Failure,
                    {},
                    e.message + " (cannot replay live video at " + std::to_string(target.seconds()) + " s)",
                    Reason::Unreachable,
                    e.code
                };
            }
            auto result = failure<VideoSample>(e, context);
            if (result.status == Status::Failure) {
                result.error += " (video stream " + std::to_string(info_.videoStream) + ", target " +
                                std::to_string(target.seconds()) + " s)";
                if (!recovery.first.empty()) {
                    result.error += " after " + recovery.first;
                }
                if (!info_.fallback.empty()) {
                    result.error += " after " + info_.fallback;
                }
            }
            return result;
        }
    }
    return {Status::Failure, {}, "Video recovery exhausted", Reason::Seek};
}

void DecoderSession::openAudio() {
    for (int index : info_.audioStreams) {
        auto& lane = audio_[index];
        if (lane.decoder.isOpen()) {
            continue;
        }
        const auto& selected = stream(index);
        const int code = lane.decoder.open(selected, {DecoderBackend::Software});
        if (code < 0) {
            fail(Reason::Decode, "Cannot open audio stream " + std::to_string(index), code);
        }
        // The source owns sample-rate conversion only. Speaker routing and
        // downmix are performed on the delivered slice in the compositor.
        lane.output = config_.audio;
        lane.output.channels = selected.codec.channels();
        lane.output.channelMask = selected.codec.audio.channelMask;
        lane.output.layout = selected.codec.audio.channelMask == AV_CH_LAYOUT_7POINT1_WIDE
                                 ? ChannelLayout::_7_1_Wide
                                 : defaultLayout(lane.output.channels);
        if (!lane.output.valid()) {
            fail(Reason::Decode, "Invalid output audio format");
        }
        const auto start = selected.startTime - selected.originTime;
        if (selected.durationKnown && selected.duration > 0 && start <= INT64_MAX - selected.duration) {
            lane.knownEnd = av_rescale_q(
                start + selected.duration, selected.codec.timeBase.toAVRational(), {1, lane.output.sampleRate}
            );
        }
    }
}

void DecoderSession::feedAudio(
    AudioDecodeState& lane,
    const MediaFrame& packet,
    int64_t begin,
    const Context& context
) {
    auto append = [&](std::shared_ptr<AudioFrame> frame) {
        if (lane.resampler.failed()) {
            fail(Reason::Decode, "Audio resampling failed");
        }
        if (!lane.cache.append(std::move(frame), begin)) {
            fail(Reason::Resource, "Audio cache budget exceeded");
        }
    };
    auto drain = [&] {
        while (auto tail = lane.resampler.drain()) {
            append(std::move(tail));
        }
        if (lane.resampler.failed()) {
            fail(Reason::Decode, "Resampler drain failed");
        }
    };
    if (!lane.decoder.push(packet)) {
        fail(Reason::Decode, "Audio packet rejected", lane.decoder.lastError());
    }
    for (;;) {
        // Finish this packet before the next cancellation checkpoint. A
        // partially consumed resampler cannot be resumed as a fresh packet.
        auto item = lane.decoder.pull(context.generation);
        if (lane.decoder.lastError() < 0) {
            fail(Reason::Decode, "Audio receive failed", lane.decoder.lastError());
        }
        if (item.type == MediaFrameType::Eof) {
            drain();
            lane.drained = true;
            return;
        }
        auto frame = item.audioFrame();
        if (!frame) {
            return;
        }
        ++stats_.audioFrames;
        if (lane.phaseAnchor) {
            if (!frame->hasPosition() || frame->position() > *lane.phaseAnchor) {
                fail(Reason::Seek, "Unverified audio landing");
            }
            const auto skip = *lane.phaseAnchor - frame->position();
            if (skip >= frame->samples()) {
                continue;
            }
            if (skip > 0) {
                auto trimmed = std::make_shared<AudioFrame>();
                trimmed->setSpec(frame->spec());
                trimmed->setPosition(*lane.phaseAnchor);
                trimmed->setSamples(frame->samples() - static_cast<int>(skip), true);
                for (int c = 0; c < frame->spec().channels; ++c) {
                    std::copy_n(frame->channelRo(c) + skip, trimmed->samples(), trimmed->channelRw(c));
                }
                frame = std::move(trimmed);
            }
            lane.phaseAnchor.reset();
        }
        if (frame->hasPosition() && lane.expectedInput &&
            std::abs(static_cast<long double>(frame->position()) - *lane.expectedInput) > 2) {
            drain();
            lane.resampler.reset();
        }
        if (frame->hasPosition()) {
            lane.expectedInput = frame->position();
        }
        if (lane.expectedInput) {
            if (*lane.expectedInput > INT64_MAX - frame->samples()) {
                fail(Reason::Timestamp, "Audio timestamp overflow");
            }
            *lane.expectedInput += frame->samples();
        }
        append(lane.resampler.convert(*frame, lane.output));
    }
}

// An integral resampling cycle plus pre-roll reconstructs the phase of
// independently decodable PCM. Compressed streams may depend on priming,
// bit reservoirs or noise state. Replay those from their known origin.
bool DecoderSession::positionAudio(PacketReader& input, int64_t begin, bool rewind, const Context& context) {
    if (!info_.seekable || info_.sharedInput || audio_.size() != 1) {
        return false;
    }
    auto& [index, lane] = *audio_.begin();
    const auto& selected = stream(index);
    const auto rate = selected.codec.sampleRate();
    const auto out = lane.output.sampleRate;
    const auto id = static_cast<AVCodecID>(selected.codec.nativeCodecId);
    if (rate <= 0 || selected.startTime != selected.originTime ||
        selected.codec.timeBase != Rational(1, rate) ||
        !std::string_view(avcodec_get_name(id)).starts_with("pcm_") || av_get_exact_bits_per_sample(id) < 8) {
        return false;
    }
    if (lane.knownEnd && begin >= *lane.knownEnd) {
        return false;
    }
    const auto frontier = std::max<int64_t>(0, lane.cache.until);
    if (!rewind && (lane.drained || begin <= frontier || begin - frontier < out)) {
        return false;
    }
    const auto target = av_rescale_q(begin, {1, out}, {1, rate});
    const int64_t cycle = rate / std::gcd(rate, out);
    if (target <= 8192 + cycle) {
        return false;
    }
    const auto anchor = (target - 4096) / cycle * cycle;
    check(context);
    ++stats_.seeks;
    const int code = input.seek(static_cast<double>(anchor - 2048) / rate, index);
    if (code < 0) {
        fail(Reason::Seek, "Audio positioning failed", code);
    }
    lane.decoder.flush();
    lane.resampler.reset();
    lane.expectedInput.reset();
    lane.cache = {};
    lane.drained = false;
    lane.phaseAnchor = anchor;
    lane.cache.discarded = av_rescale_q(anchor + 2048, {1, rate}, {1, out});
    ++stats_.flushes;
    ++stats_.audioLocalSeeks;
    return true;
}

AudioSamples DecoderSession::readAudio(int64_t begin, int64_t end, const Context& context, bool fromOrigin) {
    bool rewind = false;
    for (const auto& [index, lane] : audio_) {
        rewind |= begin < lane.cache.discarded;
    }
    if (rewind && !info_.seekable) {
        fail(Reason::Unreachable, "Cannot rewind live audio");
    }
    auto* input = &reader(false, context);
    openAudio();
    // A rewind may discard the entire old index. Pin a common, fully
    // covered suffix before moving any lane, then read only the missing prefix.
    const auto requestedEnd = end;
    AudioSamples suffix;
    Reservation<Resource::AudioBytes> pinned;
    if (rewind && !fromOrigin && begin < end) {
        int64_t split = begin;
        for (const auto& [index, lane] : audio_) {
            split = std::max(split, lane.cache.discarded);
        }
        if (split > begin && split < end) {
            for (int index : info_.audioStreams) {
                const auto& lane = audio_.at(index);
                const size_t bytes = static_cast<size_t>(end - split) * lane.output.channels * sizeof(float);
                if (lane.cache.covered(split, end) != end - split || !pinned.grow(bytes)) {
                    break;
                }
                suffix.push_back(lane.cache.slice(index, split, end));
            }
            if (suffix.size() == audio_.size()) {
                end = split;
            } else {
                suffix.clear();
                pinned.clear();
            }
        }
    }
    if (!fromOrigin) {
        InterruptScope interrupt(*input, context);
        if (!positionAudio(*input, begin, rewind, context) && rewind) {
            invalidate(false);
            ++stats_.audioOriginReplays;
        }
    }
    if (audioInvalid_) {
        input = &reader(false, context);
        openAudio();
    }
    InterruptScope interrupt(*input, context);
    uint64_t reused = 0;
    for (const auto& [index, lane] : audio_) {
        reused += lane.cache.covered(begin, end);
    }
    while (std::any_of(audio_.begin(), audio_.end(), [end](const auto& pair) {
        return pair.second.needs(end);
    })) {
        check(context);
        auto packet = nextPacket(*input, false, context);
        if (packet.type == MediaFrameType::Eof) {
            for (auto& [index, lane] : audio_) {
                if (!lane.drained) {
                    feedAudio(lane, packet, begin, context);
                }
                if (lane.phaseAnchor) {
                    fail(Reason::Seek, "Audio seek reached EOF before anchor");
                }
            }
        } else {
            feedAudio(audio_.at(packet.metadata.streamIndex), packet, begin, context);
        }
    }
    AudioSamples result;
    bool ended = true;
    for (int index : info_.audioStreams) {
        auto& lane = audio_.at(index);
        // A stream can legitimately end before its siblings. Only compare
        // against its own duration, allowing for codec padding and rounding.
        if (lane.drained && lane.knownEnd && *lane.knownEnd > 0 && lane.cache.until < end &&
            lane.cache.until < *lane.knownEnd - lane.output.sampleRate / 10) {
            fail(
                Reason::Decode, "Premature EOF in audio stream " + std::to_string(index), AVERROR_INVALIDDATA
            );
        }
        result.push_back(lane.cache.slice(index, begin, end));
        result.back().channels = lane.output.channels;
        result.back().channelMask = lane.output.channelMask;
        auto& slice = result.back();
        if (!suffix.empty()) {
            const auto& tail = suffix[result.size() - 1];
            auto combined = std::make_shared<AudioFrame>();
            combined->setSpec(lane.output);
            combined->setPosition(begin);
            combined->setSamples(static_cast<int>(requestedEnd - begin), true);
            for (int c = 0; c < lane.output.channels; ++c) {
                if (slice.pcm) {
                    std::copy_n(slice.pcm->channelRo(c), slice.pcm->samples(), combined->channelRw(c));
                }
                std::copy_n(
                    tail.pcm->channelRo(c), requestedEnd - end, combined->channelRw(c) + (end - begin)
                );
            }
            slice.pcm = std::move(combined);
            if (!slice.valid.empty() && slice.valid.back().second == end) {
                slice.valid.back().second = requestedEnd;
            } else {
                slice.valid.emplace_back(end, requestedEnd);
            }
            reused += requestedEnd - end;
            ended = false;
        }
        int64_t coveredUntil = begin;
        for (auto [left, right] : slice.valid) {
            if (left > coveredUntil) {
                slice.gaps.emplace_back(coveredUntil, left);
            }
            coveredUntil = right;
        }
        if (coveredUntil < requestedEnd) {
            slice.gaps.emplace_back(coveredUntil, requestedEnd);
        }
        ended &= !lane.needs(end) && lane.cache.until <= begin;
    }
    check(context);
    if (ended) {
        return {};
    }
    stats_.audioReusedSamples += reused;
    for (auto& [index, lane] : audio_) {
        if (!suffix.empty()) {
            lane.delivered = requestedEnd;
        } else if (lane.cache.until != INT64_MIN) {
            lane.delivered = std::min(end, lane.cache.until);
        }
    }
    return result;
}

MediaResult<AudioSamples> DecoderSession::audioSamples(int64_t begin, int64_t end, const Context& context) {
    if (context.stopped()) {
        return {Status::Cancelled};
    }
    if (begin < 0 || end < begin || end - begin > 1048576) {
        return {Status::Failure, {}, "Invalid source sample interval", Reason::Timestamp};
    }
    if (info_.audioStreams.empty()) {
        return {Status::End};
    }
    Recovery recovery;
    bool fromOrigin = false;
    for (;;) {
        try {
            auto samples = readAudio(begin, end, context, fromOrigin);
            if (samples.empty()) {
                return {Status::End};
            }
            return {Status::Succeeded, std::move(samples)};
        } catch (const Error& e) {
            if (e.code != AVERROR_EXIT && e.reason != Reason::Unreachable && e.code != AVERROR(ENOBUFS)) {
                invalidate(false);
            }
            if (!fromOrigin && e.reason == Reason::Seek && info_.seekable && !context.stopped() &&
                Recovery::Clock::now() < recovery.deadline) {
                ++stats_.retries;
                ++stats_.audioOriginReplays;
                fromOrigin = true;
                continue;
            }
            auto result = failure<AudioSamples>(e, context);
            if (result.status == Status::Failure) {
                result.error +=
                    " (audio samples [" + std::to_string(begin) + ", " + std::to_string(end) + "))";
            }
            return result;
        }
    }
}

} // namespace heisenberg::media_source
