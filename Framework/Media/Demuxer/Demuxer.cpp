//
// Created by NiceFold on 2026/6/21.
//

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
}

#include <Media/Demuxer/Demuxer.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace heisenberg {
namespace demuxer {

Demuxer::Demuxer() = default;

Demuxer::~Demuxer() {
    close();
}

int Demuxer::open(const std::string& url) {
    close();
    if (interrupt(this)) {
        return AVERROR_EXIT;
    }

    AVFormatContext* ctx = avformat_alloc_context();
    if (!ctx) {
        return AVERROR(ENOMEM);
    }
    ctx->interrupt_callback = AVIOInterruptCB{&Demuxer::interrupt, this};
    int ret = avformat_open_input(&ctx, url.c_str(), nullptr, nullptr);
    if (ret < 0) {
        return ret;
    }

    // A superseded preview may have finished opening the container. Starting
    // stream probing with an already cancelled request yields partial metadata.
    if (interrupt(this)) {
        avformat_close_input(&ctx);
        return AVERROR_EXIT;
    }
    // Interrupting a local probe in the middle of its first packet makes FFmpeg
    // diagnose truncated H.264 or an unknown pixel format on a healthy file.
    // Allow up to one 60 Hz frame for probing, without delaying network I/O.
    const char* protocol = avio_find_protocol_name(url.c_str());
    if (cancelled_ && ctx->pb && (ctx->pb->seekable & AVIO_SEEKABLE_NORMAL) && protocol &&
        std::strcmp(protocol, "file") == 0) {
        probeGraceEnd_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(16);
    }
    ret = avformat_find_stream_info(ctx, nullptr);
    probeGraceEnd_ = {};
    if (interrupt(this)) {
        ret = AVERROR_EXIT;
    }
    if (ret < 0) {
        avformat_close_input(&ctx);
        return ret;
    }

    formatCtx_ = ctx;
    url_ = url;

    ret = buildStreams();
    if (ret < 0) {
        avformat_close_input(&formatCtx_);
        url_.clear();
        return ret;
    }

    return 0;
}

void Demuxer::close() {
    if (formatCtx_) {
        avformat_close_input(&formatCtx_);
        formatCtx_ = nullptr;
    }
    url_.clear();
    streams_.clear();
}

void Demuxer::setInterrupt(std::function<bool()> cancelled) {
    cancelled_ = std::move(cancelled);
}

int Demuxer::interrupt(void* opaque) noexcept {
    auto* self = static_cast<Demuxer*>(opaque);
    try {
        if (!self->cancelled_ || !self->cancelled_()) {
            return 0;
        }
        return std::chrono::steady_clock::now() >= self->probeGraceEnd_ ? 1 : 0;
    } catch (...) {
        return 1;
    } // Never unwind through FFmpeg's C callback.
}

std::shared_ptr<Packet> Demuxer::readPacket() {
    return readPacketResult().packet;
}

PacketReadResult Demuxer::readPacketResult() {
    if (!formatCtx_) {
        return {ReadStatus::Failure, {}, AVERROR(EINVAL)};
    }
    while (true) {
        if (interrupt(this)) {
            return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
        }
        AVPacket avpkt = {};
        int ret = av_read_frame(formatCtx_, &avpkt);
        if (ret < 0) {
            av_packet_unref(&avpkt);
            if (ret == AVERROR_EXIT || interrupt(this)) {
                return {ReadStatus::Cancelled, {}, ret};
            }
            if (ret == AVERROR(EAGAIN)) {
                return {ReadStatus::Again, {}, ret};
            }
            return {ret == AVERROR_EOF ? ReadStatus::End : ReadStatus::Failure, {}, ret};
        }
        // Some protocols return a partial packet when their AVIO interrupt
        // fires. Never let it masquerade as corrupt media or enter a cache.
        if ((avpkt.flags & AV_PKT_FLAG_CORRUPT) && interrupt(this)) {
            av_packet_unref(&avpkt);
            return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
        }
        if (findStream(avpkt.stream_index)) {
            auto packet = avpacketToPacket(&avpkt);
            av_packet_unref(&avpkt);
            return {ReadStatus::Packet, std::move(packet), 0};
        }
        // Subtitle, attachment, and data streams are not playback EOF.
        av_packet_unref(&avpkt);
    }
}

int Demuxer::seek(double seconds, int streamIndex, int flags) {
    if (!formatCtx_) {
        return -1;
    }

    if (!std::isfinite(seconds) || seconds >= static_cast<double>(INT64_MAX) / AV_TIME_BASE) {
        return AVERROR(EINVAL);
    }
    seconds = std::max(0.0, seconds);
    int64_t offset = static_cast<int64_t>(std::llround(seconds * AV_TIME_BASE));
    int64_t seekTarget = offset, origin = 0;

    if (streamIndex >= 0) {
        if (streamIndex >= static_cast<int>(formatCtx_->nb_streams)) {
            return -1;
        }

        AVStream* stream = formatCtx_->streams[streamIndex];
        seekTarget = av_rescale_q(offset, AV_TIME_BASE_Q, stream->time_base);

        if (const auto* selected = findStream(streamIndex); selected && selected->originKnown) {
            origin = selected->originTime;
        }
    } else if (formatCtx_->start_time != AV_NOPTS_VALUE) {
        origin = formatCtx_->start_time;
    }

    if (seekTarget < 0 || origin > INT64_MAX - seekTarget) {
        return AVERROR(EINVAL);
    }
    return av_seek_frame(formatCtx_, streamIndex, seekTarget + origin, flags);
}

double Demuxer::duration() const {
    if (!formatCtx_) {
        return -1.0;
    }
    double result = formatCtx_->duration == AV_NOPTS_VALUE
                        ? -1.0
                        : static_cast<double>(formatCtx_->duration) / AV_TIME_BASE;
    for (const auto& stream : streams_) {
        if (stream.attachedPicture || !stream.durationKnown) {
            continue;
        }
        result =
            std::max(result, stream.codec.toSeconds(stream.startTime - stream.originTime + stream.duration));
    }
    return result;
}

KeyframeWindow Demuxer::keyframes(int stream, int64_t ticks) const {
    KeyframeWindow result;
    const auto* selected = findStream(stream);
    if (!selected || !selected->originKnown || ticks < 0 || selected->originTime > INT64_MAX - ticks) {
        return result;
    }
    AVStream* source = formatCtx_->streams[stream];
    const int count = avformat_index_get_entries_count(source);
    if (count <= 0) {
        return result;
    }
    const int64_t origin = selected->originTime;
    const int64_t target = origin + ticks;
    auto lookup = [&](int64_t time, int flags) -> std::optional<int64_t> {
        const int index = av_index_search_timestamp(source, time, flags);
        if (index < 0) {
            return {};
        }
        const auto* entry = avformat_index_get_entry(source, index);
        if (!entry || !(entry->flags & AVINDEX_KEYFRAME) || (entry->flags & AVINDEX_DISCARD_FRAME) ||
            entry->timestamp < origin || (origin < 0 && entry->timestamp > INT64_MAX + origin)) {
            return {};
        }
        return entry->timestamp - origin;
    };
    result.before = lookup(target, AVSEEK_FLAG_BACKWARD);
    if (result.before && *result.before > 0) {
        result.earlier = lookup(origin + *result.before - 1, AVSEEK_FLAG_BACKWARD);
    }
    if (target < INT64_MAX) {
        result.next = lookup(target + 1, 0);
    }
    const auto* last = avformat_index_get_entry(source, count - 1);
    result.covered = result.before && last && last->timestamp >= target;
    return result;
}

bool Demuxer::seekable() const {
    if (!formatCtx_ || !formatCtx_->pb) {
        return false;
    }
    return (formatCtx_->pb->seekable & AVIO_SEEKABLE_NORMAL) != 0;
}

double Demuxer::startTime() const {
    if (!formatCtx_ || formatCtx_->start_time == AV_NOPTS_VALUE) {
        return 0.0;
    }
    return static_cast<double>(formatCtx_->start_time) / AV_TIME_BASE;
}

std::string Demuxer::formatName() const {
    if (!formatCtx_ || !formatCtx_->iformat || !formatCtx_->iformat->name) {
        return {};
    }
    return formatCtx_->iformat->name;
}

CodecParams::ID Demuxer::mapCodecId(AVCodecID id) {
    switch (id) {
    case AV_CODEC_ID_H264:
        return CodecParams::H264;
    case AV_CODEC_ID_HEVC:
        return CodecParams::HEVC;
    case AV_CODEC_ID_VP9:
        return CodecParams::VP9;
    case AV_CODEC_ID_AV1:
        return CodecParams::AV1;
    case AV_CODEC_ID_AAC:
        return CodecParams::AAC;
    case AV_CODEC_ID_MP3:
        return CodecParams::MP3;
    case AV_CODEC_ID_OPUS:
        return CodecParams::OPUS;
    case AV_CODEC_ID_FLAC:
        return CodecParams::FLAC;
    case AV_CODEC_ID_VORBIS:
        return CodecParams::VORBIS;
    default:
        return CodecParams::UNKNOWN;
    }
}

CodecParams Demuxer::avstreamToCodecparams(const AVStream* avstream) {
    CodecParams params;
    AVCodecParameters* codecPar = avstream->codecpar;

    if (codecPar->codec_type == AVMEDIA_TYPE_VIDEO) {
        params.type = CodecParams::VIDEO;
        params.video.color = streamColor(*codecPar);
        params.video.spec = params.video.color.spec;
    } else if (codecPar->codec_type == AVMEDIA_TYPE_AUDIO) {
        params.type = CodecParams::AUDIO;
    }

    params.codecId = mapCodecId(codecPar->codec_id);
    params.nativeCodecId = static_cast<int>(codecPar->codec_id);
    params.codecTag = codecPar->codec_tag;
    params.bitRate = codecPar->bit_rate;

    if (codecPar->extradata && codecPar->extradata_size > 0) {
        params.setExtradata(codecPar->extradata, static_cast<size_t>(codecPar->extradata_size));
    }

    params.video.spec.width = codecPar->width;
    params.video.spec.height = codecPar->height;

    AVRational fps = avstream->avg_frame_rate;
    if (fps.num <= 0 || fps.den <= 0) {
        fps = avstream->r_frame_rate;
    }
    params.video.spec.frameRate = Rational(fps.num, fps.den > 0 ? fps.den : 1);

    AVRational sar = codecPar->sample_aspect_ratio;
    if (sar.num <= 0 || sar.den <= 0) {
        sar.num = 1;
        sar.den = 1;
    }
    params.video.spec.sampleAspect = Rational(sar.num, sar.den);

    params.audio.spec.sampleRate = codecPar->sample_rate;
    params.audio.spec.channels = codecPar->ch_layout.nb_channels;
    params.video.bitDepth = params.video.spec.bitDepth;
    params.audio.bitDepth = codecPar->bits_per_raw_sample;
    params.audio.blockAlign = codecPar->block_align;
    params.audio.sampleFormat = codecPar->format;
    params.audio.codedBitDepth = codecPar->bits_per_coded_sample;
    if (codecPar->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) {
        params.audio.channelMask = codecPar->ch_layout.u.mask;
    }

    params.timeBase = Rational(avstream->time_base.num, avstream->time_base.den);
    params.video.spec.timeBase = params.timeBase;
    params.video.color.spec = params.video.spec;

    return params;
}

int Demuxer::buildStreams() {
    streams_.clear();
    // Use one origin for the entire source, not each stream's individual start.
    // Otherwise delayed audio would incorrectly be shifted to video time zero.
    int64_t origin = formatCtx_->start_time;
    if (origin == AV_NOPTS_VALUE) {
        for (unsigned i = 0; i < formatCtx_->nb_streams; ++i) {
            const auto* stream = formatCtx_->streams[i];
            if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) ||
                (stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO &&
                 stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) ||
                stream->start_time == AV_NOPTS_VALUE) {
                continue;
            }
            const auto start = av_rescale_q(stream->start_time, stream->time_base, AV_TIME_BASE_Q);
            if (origin == AV_NOPTS_VALUE || start < origin) {
                origin = start;
            }
        }
    }

    for (unsigned i = 0; i < formatCtx_->nb_streams; i++) {
        AVStream* avs = formatCtx_->streams[i];
        AVMediaType avType = avs->codecpar->codec_type;

        if (avType != AVMEDIA_TYPE_VIDEO && avType != AVMEDIA_TYPE_AUDIO) {
            continue;
        }

        Stream s;
        s.index = static_cast<int>(i);
        s.demuxerId = avs->id;
        s.type = (avType == AVMEDIA_TYPE_VIDEO) ? Stream::VIDEO : Stream::AUDIO;
        s.codec = avstreamToCodecparams(avs);
        s.attachedPicture = (avs->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
        s.originKnown = origin != AV_NOPTS_VALUE;
        s.originTime = s.originKnown ? av_rescale_q(origin, AV_TIME_BASE_Q, avs->time_base) : 0;
        s.durationKnown = avs->duration != AV_NOPTS_VALUE;
        s.duration = s.durationKnown ? avs->duration : 0;
        if (avs->start_time != AV_NOPTS_VALUE) {
            s.startTime = avs->start_time;
        } else if (formatCtx_->start_time != AV_NOPTS_VALUE) {
            s.startTime = av_rescale_q(formatCtx_->start_time, AV_TIME_BASE_Q, avs->time_base);
        }

        if (!Stream::canNormalize(s.startTime, s.originTime) ||
            (s.durationKnown && (s.duration < 0 || s.startTime - s.originTime > INT64_MAX - s.duration))) {
            return AVERROR_INVALIDDATA;
        }

        AVDictionaryEntry* langEntry = av_dict_get(avs->metadata, "language", nullptr, 0);
        if (langEntry) {
            s.language = langEntry->value;
        }

        AVDictionaryEntry* titleEntry = av_dict_get(avs->metadata, "title", nullptr, 0);
        if (titleEntry) {
            s.title = titleEntry->value;
        }

        s.isDefault = (avs->disposition & AV_DISPOSITION_DEFAULT) != 0;
        s.isForced = (avs->disposition & AV_DISPOSITION_FORCED) != 0;

        streams_.push_back(std::move(s));
    }

    return 0;
}

std::shared_ptr<Packet> Demuxer::avpacketToPacket(const AVPacket* avpkt) {
    auto packet = std::make_shared<Packet>(static_cast<size_t>(avpkt->size));

    if (avpkt->data && avpkt->size > 0) {
        std::memcpy(packet->data(), avpkt->data, static_cast<size_t>(avpkt->size));
    }

    AVStream* avs = formatCtx_->streams[avpkt->stream_index];

    packet->hasPts = avpkt->pts != AV_NOPTS_VALUE;
    packet->hasDts = avpkt->dts != AV_NOPTS_VALUE;
    packet->pts = packet->hasPts ? avpkt->pts : 0;
    packet->dts = packet->hasDts ? avpkt->dts : 0;
    packet->duration = avpkt->duration;
    packet->timeBaseNum = avs->time_base.num;
    packet->timeBaseDen = avs->time_base.den;

    packet->streamIndex = avpkt->stream_index;
    packet->keyframe = (avpkt->flags & AV_PKT_FLAG_KEY) != 0;
    packet->corrupt = (avpkt->flags & AV_PKT_FLAG_CORRUPT) != 0;
    packet->filePos = avpkt->pos;
    for (int i = 0; i < avpkt->side_data_elems; ++i) {
        const auto& data = avpkt->side_data[i];
        packet->sideData.push_back(
            {static_cast<int>(data.type), std::vector<uint8_t>(data.data, data.data + data.size)}
        );
    }

    return packet;
}

const Stream* Demuxer::findStream(int streamIndex) const {
    for (const auto& s : streams_) {
        if (s.index == streamIndex) {
            return &s;
        }
    }
    return nullptr;
}

} // namespace demuxer
} // namespace heisenberg
