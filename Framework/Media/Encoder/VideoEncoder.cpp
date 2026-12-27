#include "VideoEncoder.hpp"

#include <RenderEngine/Interop/EncoderSurface.hpp>
#include <Media/Frame/PooledFrame.hpp>

#include "Backend/EncoderDevice.hpp"
#include "EncoderInternal.hpp"

#include <algorithm>

#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>

#include <cmath>
#include <cstring>
#include <limits>

extern "C" {
#include <libavutil/common.h>
#include <libavutil/dict.h>
#include <libavutil/pixfmt.h>
}

namespace heisenberg {
using namespace encoding_detail;

namespace {
int pixelBytes(EncodedRgbFormat format) {
    switch (format) {
    case EncodedRgbFormat::RGB24:
        return 3;
    case EncodedRgbFormat::RGBA8:
        return 4;
    case EncodedRgbFormat::RGBA16F:
        return 8;
    case EncodedRgbFormat::RGBA32F:
        return 16;
    }
    throw std::invalid_argument("unsupported RGB format");
}

void validateFloatRgb(const EncodedRgbFrameView& view) {
    const bool half = view.format == EncodedRgbFormat::RGBA16F;
    if (!half && view.format != EncodedRgbFormat::RGBA32F) {
        return;
    }

    const int bytes = half ? 2 : 4;
    const uint32_t exponent = half ? 0x7c00u : 0x7f800000u;
    for (int y = 0; y < view.height; ++y) {
        auto* row = static_cast<const uint8_t*>(view.data) + y * view.rowBytes;
        for (int x = 0; x < view.width; ++x) {
            for (int channel = 0; channel < 3; ++channel) {
                uint32_t bits{};
                std::memcpy(&bits, row + (size_t(x) * 4 + channel) * bytes, bytes);
                require((bits & exponent) != exponent, "RGB contains NaN/Inf");
            }
        }
    }
}
} // namespace

void VideoEncoderSettings::validate() const {
    require(
        width > 0 && height > 0 && !(width & 1) && !(height & 1), "YUV420p requires positive even dimensions"
    );
    timeBase(frameRate);
    timeBase(sampleAspect);
    require(crf >= -1 && crf <= 51, "CRF must be -1 or 0..51");
    require(!preset.empty(), "preset must not be empty");
    require(
        codec == VideoEncodingCodec::H264 || codec == VideoEncodingCodec::H265, "unsupported video codec"
    );
    require(bitRate >= 0 && maxBitRate >= 0, "video rates must not be negative");
    require(!bitRate || crf < 0, "Conflicting video rate controls");
    require(gop >= 0 && bFrames >= 0 && threads >= 0, "video encoder counts must not be negative");
    require(pass >= 0 && pass <= 2, "video pass must be 0, 1, or 2");
    if (pass) {
        require(
            codec == VideoEncodingCodec::H264 && bitRate > 0 && !statsPath.empty(),
            "Invalid two-pass configuration"
        );
    }
}

struct VideoEncoder::Impl {
    // Close the codec before unregistering persistent CUDA pointers.
    std::unique_ptr<renderer::EncoderSurface> surface;
    std::unique_ptr<renderer::PlaceboConverter> converter;
    CodecPtr context;

    bool drained = false, failed = false;
    int64_t lastPts = -1;

    explicit Impl(const VideoEncoderSettings& settings) {
        settings.validate();
        require(
            settings.width > 0 && settings.height > 0 && !(settings.width & 1) && !(settings.height & 1),
            "YUV420p requires positive even dimensions"
        );
        encoding_detail::timeBase(settings.frameRate);
        encoding_detail::timeBase(settings.sampleAspect);
        require(settings.crf >= -1 && settings.crf <= 51, "CRF must be -1 or 0..51");
        require(!settings.preset.empty(), "preset must not be empty");
        require(
            settings.codec == VideoEncodingCodec::H264 || settings.codec == VideoEncodingCodec::H265,
            "unsupported video codec"
        );
        const bool hevc = settings.codec == VideoEncodingCodec::H265;
        const auto software = hevc ? "libx265" : "libx264";
        const auto name = settings.implementation.empty() ? std::string(software) : settings.implementation;
        const bool hardware = name != software;
        const AVCodec* codec = avcodec_find_encoder_by_name(name.c_str());
        if (!codec || codec->id != (hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264)) {
            throw EncodingError(name + " unavailable or wrong codec");
        }
        require(
            settings.bitRate >= 0 && (!settings.bitRate || settings.crf < 0),
            "Conflicting video rate controls"
        );
        require(!hardware || settings.bitRate > 0, "Hardware encoder requires a target bit rate");
        context.reset(avcodec_alloc_context3(codec));
        if (!context) {
            throw std::bad_alloc();
        }
        context->width = settings.width;
        context->height = settings.height;
        context->time_base = av_inv_q(settings.frameRate);
        context->framerate = settings.frameRate;
        context->sample_aspect_ratio = settings.sampleAspect;
        context->pix_fmt = hardware ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        if (hardware) {
            if (!settings.adapterLuid) {
                throw EncodingError("Missing hardware encoder adapter");
            }
            if (name.ends_with("_nvenc") || name.ends_with("_amf")) {
                try {
                    surface =
                        std::make_unique<renderer::EncoderSurface>(*context, name, settings.adapterLuid);
                } catch (const std::exception& error) {
                    throw EncodingError(name + " GPU interop: " + error.what());
                }
            } else {
                bindEncoderDevice(*context, name, settings.adapterLuid);
            }
        }
        const auto expectedFormat = context->pix_fmt;
        context->thread_count = settings.threads;
        if (settings.bitRate) {
            context->bit_rate = settings.bitRate;
        }
        if (settings.maxBitRate) {
            context->rc_max_rate = settings.maxBitRate;
            context->rc_buffer_size = settings.maxBitRate;
        }
        context->color_range = AVCOL_RANGE_MPEG;
        context->colorspace = AVCOL_SPC_BT709;
        context->color_primaries = AVCOL_PRI_BT709;
        context->color_trc = AVCOL_TRC_BT709;
        context->chroma_sample_location = AVCHROMA_LOC_CENTER;
        context->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        context->max_b_frames = settings.bFrames;
        context->gop_size =
            settings.gop
                ? settings.gop
                : static_cast<int>(std::clamp<int64_t>(
                      av_rescale_rnd(2, settings.frameRate.num, settings.frameRate.den, AV_ROUND_UP), 1, 600
                  ));
        if (hevc) {
            context->codec_tag = MKTAG('h', 'v', 'c', '1');
        }
        AVDictionary* options = nullptr;
        const std::string crf = std::to_string(settings.crf < 0 ? (hevc ? 24 : 20) : settings.crf);
        try {
            if (settings.pass) {
                require(
                    !hardware && !hevc && settings.bitRate && !settings.statsPath.empty() &&
                        (settings.pass == 1 || settings.pass == 2),
                    "Invalid two-pass configuration"
                );
                context->flags |= settings.pass == 1 ? AV_CODEC_FLAG_PASS1 : AV_CODEC_FLAG_PASS2;
                check(av_dict_set(&options, "stats", settings.statsPath.c_str(), 0), "set statistics path");
            }
            if (!hardware) {
                check(av_dict_set(&options, "preset", settings.preset.c_str(), 0), "set preset");
            }
            if (!settings.bitRate) {
                check(av_dict_set(&options, "crf", crf.c_str(), 0), "set CRF");
            }
            // hvc1 requires parameter sets in extradata, not repeated in samples.
            if (hevc && !hardware) {
                check(av_dict_set(&options, "x265-params", "repeat-headers=0", 0), "set x265 parameters");
            }
            check(avcodec_open2(context.get(), codec, &options), "avcodec_open2(video)");
            if (av_dict_count(options)) {
                throw EncodingError("video encoder left unrecognized options");
            }
        } catch (...) {
            av_dict_free(&options);
            throw;
        }
        av_dict_free(&options);
        if (context->pix_fmt != expectedFormat || context->width != settings.width ||
            context->height != settings.height ||
            av_cmp_q(context->time_base, av_inv_q(settings.frameRate)) ||
            context->colorspace != AVCOL_SPC_BT709 || context->color_range != AVCOL_RANGE_MPEG) {
            throw EncodingError(name + " changed required video parameters");
        }
    }

    void state() const {
        if (failed) {
            throw EncodingError("video encoder failed; discard this instance");
        }
        if (drained) {
            throw EncodingError("video encoder already drained");
        }
    }

    static std::shared_ptr<AVFrame> convert(
        const EncodedRgbFrameView& view,
        int width,
        int height,
        bool nv12,
        std::shared_ptr<AVFrame> yuv,
        std::unique_ptr<renderer::PlaceboConverter>& converter
    ) {
        const int bytes = pixelBytes(view.format);
        require(view.data != nullptr, "RGB data is null");
        require(
            view.width > 0 && view.height > 0 && width > 0 && height > 0 && !(width & 1) && !(height & 1),
            "Invalid video conversion size"
        );
        const int64_t minimumRow = static_cast<int64_t>(view.width) * bytes;
        require(
            view.rowBytes >= minimumRow &&
                view.rowBytes <= std::numeric_limits<std::ptrdiff_t>::max() / view.height,
            "invalid or overflowing RGB stride"
        );
        if (!yuv) {
            yuv = VideoEncoder::reserveInput(width, height, nv12);
        }
        require(
            yuv->width == width && yuv->height == height &&
                yuv->format == (nv12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P) &&
                av_frame_is_writable(yuv.get()),
            "Encoder input is still in use"
        );
        require(view.rowBytes <= INT_MAX, "RGB stride exceeds AVFrame limits");
        validateFloatRgb(view);

        AVFrame rgb{};
        rgb.data[0] = const_cast<uint8_t*>(static_cast<const uint8_t*>(view.data));
        rgb.linesize[0] = static_cast<int>(view.rowBytes);
        rgb.width = view.width;
        rgb.height = view.height;
        switch (view.format) {
        case EncodedRgbFormat::RGB24:
            rgb.format = AV_PIX_FMT_RGB24;
            break;
        case EncodedRgbFormat::RGBA8:
            rgb.format = AV_PIX_FMT_RGBA;
            break;
        case EncodedRgbFormat::RGBA16F:
            rgb.format = AV_PIX_FMT_RGBAF16;
            break;
        case EncodedRgbFormat::RGBA32F:
            rgb.format = AV_PIX_FMT_RGBAF32;
            break;
        }
        if (!converter) {
            converter = std::make_unique<renderer::PlaceboConverter>();
        }
        converter->convert(rgb, *yuv);
        return yuv;
    }
};

VideoEncoder::VideoEncoder(const VideoEncoderSettings& settings) : impl_(std::make_unique<Impl>(settings)) {}

VideoEncoder::~VideoEncoder() = default;

CodecParameters VideoEncoder::codecParameters() const {
    return CodecParameters(*impl_->context);
}

AVRational VideoEncoder::timeBase() const noexcept {
    return impl_->context->time_base;
}

EncodedPackets VideoEncoder::encode(const EncodedRgbFrameView& rgb, int64_t pts) {
    impl_->state();
    require(
        rgb.width == impl_->context->width && rgb.height == impl_->context->height,
        "RGB dimensions do not match encoder"
    );
    return encodePrepared(
        *Impl::convert(
            rgb, rgb.width, rgb.height, impl_->context->pix_fmt == AV_PIX_FMT_NV12, {}, impl_->converter
        ),
        pts
    );
}

std::shared_ptr<AVFrame> VideoEncoder::reserveInput(int width, int height, bool nv12) {
    require(width > 0 && height > 0 && !(width & 1) && !(height & 1), "Invalid video conversion size");
    std::shared_ptr<AVFrame> yuv(frame().release(), FrameDeleter{});
    yuv->format = nv12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
    yuv->width = width;
    yuv->height = height;
    yuv->color_range = AVCOL_RANGE_MPEG;
    yuv->colorspace = AVCOL_SPC_BT709;
    yuv->color_primaries = AVCOL_PRI_BT709;
    yuv->color_trc = AVCOL_TRC_BT709;
    yuv->chroma_location = AVCHROMA_LOC_CENTER;
    if (!allocatePooledFrame(*yuv, "encoder input", true)) {
        throw EncodingError("Encoder input budget exhausted");
    }
    return yuv;
}

std::shared_ptr<AVFrame> VideoEncoder::prepare(const AVFrame& rgb, int w, int h, bool nv12) {
    return prepareInto(rgb, w, h, nv12, {});
}

std::shared_ptr<AVFrame>
VideoEncoder::prepareInto(const AVFrame& rgb, int w, int h, bool nv12, std::shared_ptr<AVFrame> input) {
    require(
        !rgb.hw_frames_ctx && (rgb.format == AV_PIX_FMT_RGBAF32 || rgb.format == AV_PIX_FMT_RGBAF16),
        "Expected floating point RGBA"
    );
    std::unique_ptr<renderer::PlaceboConverter> converter;
    return Impl::convert(
        {rgb.data[0], rgb.linesize[0], rgb.width, rgb.height,
         rgb.format == AV_PIX_FMT_RGBAF16 ? EncodedRgbFormat::RGBA16F : EncodedRgbFormat::RGBA32F},
        w, h, nv12, std::move(input), converter
    );
}

bool VideoEncoder::usesGpuInput() const noexcept {
    return bool(impl_->surface);
}

std::shared_ptr<AVFrame> VideoEncoder::prepareGpu(const renderer::RenderedFrame& frame) {
    impl_->state();
    if (!impl_->surface) {
        throw EncodingError("Encoder has no native GPU input");
    }
    return impl_->surface->convert(frame);
}

EncodedPackets VideoEncoder::encodePrepared(const AVFrame& input, int64_t pts) {
    impl_->state();
    require(pts == impl_->lastPts + 1 && pts < INT64_MAX, "Video input is not continuous from zero");
    require(
        input.width == impl_->context->width && input.height == impl_->context->height &&
            input.format == impl_->context->pix_fmt && input.color_range == AVCOL_RANGE_MPEG &&
            input.colorspace == AVCOL_SPC_BT709 && input.buf[0] && input.data[0] &&
            (impl_->surface
                 ? input.hw_frames_ctx && input.hw_frames_ctx->data == impl_->context->hw_frames_ctx->data
                 : input.data[1] && (input.format == AV_PIX_FMT_NV12 || input.data[2])),
        "Unexpected video surface"
    );
    auto yuv = frame();
    check(av_frame_ref(yuv.get(), &input), "reference video surface");
    yuv->sample_aspect_ratio = impl_->context->sample_aspect_ratio;
    yuv->pts = pts;
    yuv->duration = 1;
    EncodedPackets packets;
    try {
        send(impl_->context.get(), yuv.get(), [&](AVPacket& packet) {
            if (packet.duration <= 0) {
                packet.duration = 1;
            }
            packets.emplace_back(packet, timeBase());
        });
        impl_->lastPts = pts;
    } catch (...) {
        impl_->failed = true;
        throw;
    }
    return packets;
}

EncodedPackets VideoEncoder::encode(const AVFrame& rgb, int64_t pts) {
    require(!rgb.hw_frames_ctx, "video input must be CPU RGB");
    EncodedRgbFormat format;
    switch (rgb.format) {
    case AV_PIX_FMT_RGBA:
        format = EncodedRgbFormat::RGBA8;
        break;
    case AV_PIX_FMT_RGB24:
        format = EncodedRgbFormat::RGB24;
        break;
    case AV_PIX_FMT_RGBAF32:
        format = EncodedRgbFormat::RGBA32F;
        break;
    case AV_PIX_FMT_RGBAF16:
        format = EncodedRgbFormat::RGBA16F;
        break;
    default:
        throw std::invalid_argument("video AVFrame must be RGB24/RGBA/native RGBAF32/native RGBAF16");
    }
    return encode({rgb.data[0], rgb.linesize[0], rgb.width, rgb.height, format}, pts);
}

EncodedPackets VideoEncoder::drain() {
    if (impl_->failed) {
        throw EncodingError("video encoder failed; discard this instance");
    }
    if (impl_->drained) {
        return {};
    }
    EncodedPackets packets;
    try {
        send(impl_->context.get(), nullptr, [&](AVPacket& packet) {
            if (packet.duration <= 0) {
                packet.duration = 1;
            }
            packets.emplace_back(packet, timeBase());
        });
        impl_->drained = true;
    } catch (...) {
        impl_->failed = true;
        throw;
    }
    return packets;
}
} // namespace heisenberg
