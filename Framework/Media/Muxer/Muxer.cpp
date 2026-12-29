#include "Muxer.hpp"

#include <Media/Encoder/EncoderInternal.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <numeric>

#include <windows.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/intreadwrite.h>
}

namespace heisenberg {
using namespace encoding_detail;

namespace {
int writeHandle(void* opaque, const uint8_t* data, int size) {
    auto handle = static_cast<HANDLE>(opaque);
    int written = 0;
    while (written < size) {
        DWORD count = 0;
        if (!WriteFile(handle, data + written, static_cast<DWORD>(size - written), &count, nullptr) ||
            count == 0) {
            return AVERROR(EIO);
        }
        written += static_cast<int>(count);
    }
    return written;
}

int64_t seekHandle(void* opaque, int64_t offset, int whence) {
    auto handle = static_cast<HANDLE>(opaque);
    if (whence & AVSEEK_SIZE) {
        LARGE_INTEGER size{};
        return GetFileSizeEx(handle, &size) ? size.QuadPart : AVERROR(EIO);
    }
    whence &= ~AVSEEK_FORCE;
    DWORD method = whence == SEEK_SET   ? FILE_BEGIN
                   : whence == SEEK_CUR ? FILE_CURRENT
                   : whence == SEEK_END ? FILE_END
                                        : 0xffffffff;
    if (method == 0xffffffff) {
        return AVERROR(EINVAL);
    }
    LARGE_INTEGER distance{}, result{};
    distance.QuadPart = offset;
    return SetFilePointerEx(handle, distance, &result, method) ? result.QuadPart : AVERROR(EIO);
}
} // namespace

struct Muxer::Impl {
    AVFormatContext* context = nullptr;
    bool borrowedIo = false;
    enum class State { Configuring, Open, Finished, Failed, Aborted } state = State::Configuring;
    std::vector<int64_t> lastDts;

    struct Duration {
        int64_t value;
        AVRational timeBase;
    };

    std::vector<std::optional<Duration>> durations;

    explicit Impl(const std::string& format) {
        require(!format.empty(), "muxer format must not be empty");
        check(
            avformat_alloc_output_context2(&context, nullptr, format.c_str(), nullptr),
            "avformat_alloc_output_context2"
        );
        if (!context) {
            throw EncodingError("could not allocate output format context");
        }
        // Do not erase AAC priming or B-frame DTS by shifting to zero. MOV's
        // edit list represents priming while the packet timeline stays intact.
        context->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    }

    ~Impl() {
        if (context) {
            if (context->pb && !(context->oformat->flags & AVFMT_NOFILE)) {
                if (borrowedIo) {
                    avio_context_free(&context->pb);
                } else {
                    avio_closep(&context->pb);
                }
            }
            avformat_free_context(context);
        }
    }

    AVStream* stream(int index) const {
        require(
            index >= 0 && static_cast<unsigned>(index) < context->nb_streams, "invalid muxer stream index"
        );
        return context->streams[index];
    }

    void openState() const {
        if (state != State::Open) {
            throw EncodingError("muxer is not open (or has failed/finished)");
        }
    }
};

Muxer::Muxer(const std::string& format) : impl_(std::make_unique<Impl>(format)) {}

Muxer::~Muxer() = default;

int Muxer::addStream(const CodecParameters& parameters, AVRational tb) {
    if (impl_->state != Impl::State::Configuring) {
        throw EncodingError("addStream must precede muxer open");
    }
    encoding_detail::timeBase(tb);
    require(parameters.native() != nullptr, "codec parameters are moved-from");
    require(
        parameters.native()->codec_type == AVMEDIA_TYPE_VIDEO ||
            parameters.native()->codec_type == AVMEDIA_TYPE_AUDIO ||
            (parameters.native()->codec_type == AVMEDIA_TYPE_SUBTITLE &&
             parameters.native()->codec_id == AV_CODEC_ID_MOV_TEXT),
        "unsupported muxer stream"
    );
    auto* stream = avformat_new_stream(impl_->context, nullptr);
    if (!stream) {
        impl_->state = Impl::State::Failed;
        throw std::bad_alloc();
    }
    try {
        check(
            avcodec_parameters_copy(stream->codecpar, parameters.native()), "avcodec_parameters_copy(muxer)"
        );
        stream->time_base = tb;
        if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            stream->avg_frame_rate = av_inv_q(tb);
        }
        // HDR10 encoders may also send parameter sets in-band (hev1).
        stream->codecpar->codec_tag = stream->codecpar->codec_id != AV_CODEC_ID_HEVC ? 0
                                      : parameters.native()->codec_tag == MKTAG('h', 'e', 'v', '1')
                                          ? MKTAG('h', 'e', 'v', '1')
                                          : MKTAG('h', 'v', 'c', '1');
        impl_->lastDts.push_back(AV_NOPTS_VALUE);
        impl_->durations.emplace_back(std::nullopt);
    } catch (...) {
        impl_->state = Impl::State::Failed;
        throw;
    }
    return stream->index;
}

int Muxer::addCover(int width, int height) {
    require(width > 0 && height > 0, "Invalid cover dimensions");
    AVCodecParameters spec{};
    spec.codec_type = AVMEDIA_TYPE_VIDEO;
    spec.codec_id = AV_CODEC_ID_MJPEG;
    spec.width = width;
    spec.height = height;
    const int index = addStream(CodecParameters(spec), {1, 1});
    impl_->stream(index)->disposition = AV_DISPOSITION_ATTACHED_PIC;
    return index;
}

void Muxer::writeCover(int stream, const std::vector<uint8_t>& jpeg) {
    require(
        impl_->stream(stream)->disposition == AV_DISPOSITION_ATTACHED_PIC && !jpeg.empty() &&
            jpeg.size() <= INT_MAX,
        "Invalid cover packet"
    );
    auto packet = encoding_detail::packet();
    check(av_new_packet(packet.get(), int(jpeg.size())), "allocate cover packet");
    std::copy(jpeg.begin(), jpeg.end(), packet->data);
    packet->pts = packet->dts = 0;
    packet->flags |= AV_PKT_FLAG_KEY;
    write(EncodedPacket(*packet, {1, 1}), stream);
}

int Muxer::addTimedText(AVRational tb) {
    // ISO/IEC 14496-17 tx3g default style, white 18px Sans, bottom centered.
    uint8_t extra[] = {0, 0,  0,   0,   1,   0xff, 0, 0, 0, 0,  0,   0,   0,   0,   0,  0,
                       0, 0,  0,   0,   0,   0,    0, 1, 0, 18, 255, 255, 255, 255, 0,  0,
                       0, 17, 'f', 't', 'a', 'b',  0, 1, 0, 1,  4,   'S', 'a', 'n', 's'};
    AVCodecParameters spec{};
    spec.codec_type = AVMEDIA_TYPE_SUBTITLE;
    spec.codec_id = AV_CODEC_ID_MOV_TEXT;
    spec.extradata = extra;
    spec.extradata_size = sizeof(extra);
    return addStream(CodecParameters(spec), tb);
}

void Muxer::writeTimedText(int stream, const std::string& text, int64_t begin, int64_t end, AVRational tb) {
    require(
        impl_->stream(stream)->codecpar->codec_id == AV_CODEC_ID_MOV_TEXT && text.size() <= UINT16_MAX &&
            end > begin && begin >= 0,
        "Invalid timed text packet"
    );
    auto packet = encoding_detail::packet();
    check(av_new_packet(packet.get(), int(text.size()) + 2), "allocate timed text packet");
    AV_WB16(packet->data, text.size());
    std::memcpy(packet->data + 2, text.data(), text.size());
    packet->pts = packet->dts = begin;
    packet->duration = end - begin;
    packet->flags |= AV_PKT_FLAG_KEY;
    write(EncodedPacket(*packet, tb), stream);
}

void Muxer::setMetadata(const std::string& key, const std::string& value, int stream) {
    if (impl_->state != Impl::State::Configuring) {
        throw EncodingError("metadata must precede open");
    }
    auto& dict = stream < 0 ? impl_->context->metadata : impl_->stream(stream)->metadata;
    check(av_dict_set(&dict, key.c_str(), value.c_str(), 0), "set metadata");
}

void Muxer::setDefault(int stream, bool enabled) {
    if (impl_->state != Impl::State::Configuring) {
        throw EncodingError("disposition must precede open");
    }
    impl_->stream(stream)->disposition = enabled ? AV_DISPOSITION_DEFAULT : 0;
}

void Muxer::open(const std::string& path) {
    if (impl_->state != Impl::State::Configuring) {
        throw EncodingError("muxer open is single-use");
    }
    require(!path.empty(), "output path must not be empty");
    require(impl_->context->nb_streams > 0, "muxer requires at least one stream");
    AVDictionary* options = nullptr;
    try {
        if (!(impl_->context->oformat->flags & AVFMT_NOFILE)) {
            check(avio_open(&impl_->context->pb, path.c_str(), AVIO_FLAG_WRITE), "avio_open(output)");
        }
        const auto* name = impl_->context->oformat->name;
        if (std::strcmp(name, "mp4") == 0 || std::strcmp(name, "mov") == 0) {
            check(av_dict_set(&options, "use_editlist", "1", 0), "set MOV edit list");
            // Represent AAC duration at sample precision rather than rounding
            // edit-list/media duration to the MOV default millisecond scale.
            int64_t scale = 1;
            for (unsigned i = 0; i < impl_->context->nb_streams; ++i) {
                scale = std::lcm(scale, int64_t(impl_->context->streams[i]->time_base.den));
                require(scale <= INT_MAX, "MOV movie timescale overflow");
            }
            check(av_dict_set_int(&options, "movie_timescale", scale, 0), "set MOV movie timescale");
        }
        check(avformat_write_header(impl_->context, &options), "avformat_write_header");
        if (av_dict_count(options)) {
            throw EncodingError("muxer left unrecognized options");
        }
        if (impl_->context->pb) {
            check(impl_->context->pb->error, "write output header");
        }
        impl_->state = Impl::State::Open;
    } catch (...) {
        av_dict_free(&options);
        impl_->state = Impl::State::Failed;
        throw;
    }
    av_dict_free(&options);
}

void Muxer::open(void* outputHandle) {
    if (impl_->state != Impl::State::Configuring) {
        throw EncodingError("muxer open is single-use");
    }
    require(outputHandle && outputHandle != INVALID_HANDLE_VALUE, "invalid output handle");
    require(impl_->context->nb_streams > 0, "muxer requires at least one stream");
    if (impl_->context->oformat->flags & AVFMT_NOFILE) {
        throw EncodingError("custom output requires a file container");
    }
    auto* buffer = static_cast<unsigned char*>(av_malloc(32768));
    if (!buffer) {
        throw std::bad_alloc();
    }
    impl_->context->pb = avio_alloc_context(buffer, 32768, 1, outputHandle, nullptr, writeHandle, seekHandle);
    if (!impl_->context->pb) {
        av_free(buffer);
        throw std::bad_alloc();
    }
    impl_->borrowedIo = true;
    AVDictionary* options = nullptr;
    try {
        const auto* name = impl_->context->oformat->name;
        if (std::strcmp(name, "mp4") == 0 || std::strcmp(name, "mov") == 0) {
            check(av_dict_set(&options, "use_editlist", "1", 0), "set MOV edit list");
            int64_t scale = 1;
            for (unsigned i = 0; i < impl_->context->nb_streams; ++i) {
                scale = std::lcm(scale, int64_t(impl_->context->streams[i]->time_base.den));
                require(scale <= INT_MAX, "MOV movie timescale overflow");
            }
            check(av_dict_set_int(&options, "movie_timescale", scale, 0), "set MOV movie timescale");
        }
        check(avformat_write_header(impl_->context, &options), "avformat_write_header");
        if (av_dict_count(options)) {
            throw EncodingError("muxer left unrecognized options");
        }
        if (impl_->context->pb) {
            check(impl_->context->pb->error, "write output header");
        }
        impl_->state = Impl::State::Open;
    } catch (...) {
        av_dict_free(&options);
        impl_->state = Impl::State::Failed;
        throw;
    }
    av_dict_free(&options);
}

AVRational Muxer::streamTimeBase(int index) const {
    return impl_->stream(index)->time_base;
}

void Muxer::setStreamDuration(int index, int64_t duration, AVRational tb) {
    impl_->openState();
    encoding_detail::timeBase(tb);
    require(duration >= 0, "negative stream duration");
    auto* stream = impl_->stream(index);
    const int64_t scaled = av_rescale_q(duration, tb, stream->time_base);
    require(scaled >= 0 && scaled != std::numeric_limits<int64_t>::max(), "stream duration overflow");
    impl_->durations[index] = Impl::Duration{duration, tb};
    stream->duration = scaled;
}

void Muxer::write(const EncodedPacket& source, int index) {
    impl_->openState();
    auto* stream = impl_->stream(index);
    require(source.native() != nullptr, "packet is moved-from");
    encoding_detail::timeBase(source.timeBase());
    auto copy = encoding_detail::packet();
    check(av_packet_ref(copy.get(), source.native()), "av_packet_ref(muxer)");
    av_packet_rescale_ts(copy.get(), source.timeBase(), stream->time_base);
    copy->time_base = stream->time_base;
    copy->stream_index = index;
    copy->pos = -1;
    require(copy->pts != AV_NOPTS_VALUE && copy->dts != AV_NOPTS_VALUE, "muxer requires known PTS and DTS");
    require(copy->duration >= 0, "negative packet duration");
    const int64_t last = impl_->lastDts[index];
    const bool nonstrict = impl_->context->oformat->flags & AVFMT_TS_NONSTRICT;
    require(
        last == AV_NOPTS_VALUE || copy->dts > last || (nonstrict && copy->dts == last),
        "non-monotonic muxer DTS"
    );
    require(copy->pts >= copy->dts, "packet PTS precedes DTS");
    const int64_t dts = copy->dts;
    // Preserve the side data in the copied packet and expose final padding in
    // the stream too (not all containers support end skip packet metadata).
    size_t skipSize = 0;
    const auto* skip = av_packet_get_side_data(copy.get(), AV_PKT_DATA_SKIP_SAMPLES, &skipSize);
    if (skip && skipSize >= 10 && stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        stream->codecpar->initial_padding =
            std::max(stream->codecpar->initial_padding, static_cast<int>(AV_RL32(skip)));
        stream->codecpar->trailing_padding =
            std::max(stream->codecpar->trailing_padding, static_cast<int>(AV_RL32(skip + 4)));
    }
    try {
        check(av_interleaved_write_frame(impl_->context, copy.get()), "av_interleaved_write_frame");
        if (impl_->context->pb) {
            check(impl_->context->pb->error, "write output packet");
        }
        impl_->lastDts[index] = dts;
    } catch (...) {
        impl_->state = Impl::State::Failed;
        throw;
    }
}

void Muxer::finish() {
    if (impl_->state == Impl::State::Finished) {
        return;
    }
    impl_->openState();
    int firstError = 0;
    const char* operation = "flush muxer packets";
    auto remember = [&](int result, const char* name) {
        if (result < 0 && firstError == 0) {
            firstError = result;
            operation = name;
        }
    };
    remember(av_interleaved_write_frame(impl_->context, nullptr), "flush muxer packets");
    for (unsigned i = 0; i < impl_->context->nb_streams; ++i) {
        if (const auto& duration = impl_->durations[i]) {
            impl_->context->streams[i]->duration =
                av_rescale_q(duration->value, duration->timeBase, impl_->context->streams[i]->time_base);
        }
    }
    remember(av_write_trailer(impl_->context), "av_write_trailer");
    if (impl_->context->pb && !(impl_->context->oformat->flags & AVFMT_NOFILE)) {
        avio_flush(impl_->context->pb);
        remember(impl_->context->pb->error, "flush output IO");
        if (impl_->borrowedIo) {
            avio_context_free(&impl_->context->pb);
        } else {
            remember(avio_closep(&impl_->context->pb), "avio_closep(output)");
        }
    }
    impl_->state = firstError < 0 ? Impl::State::Failed : Impl::State::Finished;
    check(firstError, operation);
}

void Muxer::abort(std::vector<std::string>& diagnostics) noexcept {
    if (!impl_ || impl_->state == Impl::State::Aborted || impl_->state == Impl::State::Finished) {
        return;
    }
    try {
        if (impl_->context && impl_->context->pb && !(impl_->context->oformat->flags & AVFMT_NOFILE)) {
            if (impl_->borrowedIo) {
                if (impl_->context->pb->error < 0) {
                    diagnostics.emplace_back(
                        "abort output write failed: " + std::to_string(impl_->context->pb->error)
                    );
                }
                avio_context_free(&impl_->context->pb);
            } else {
                const int result = avio_closep(&impl_->context->pb);
                if (result < 0) {
                    diagnostics.emplace_back("abort output close failed: " + std::to_string(result));
                }
            }
        }
    } catch (...) {
    }
    impl_->state = Impl::State::Aborted;
}
} // namespace heisenberg
