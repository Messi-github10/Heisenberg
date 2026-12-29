#include "VideoMetadata.hpp"
extern "C" {
#include <libavcodec/codec_par.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/pixdesc.h>
}
#include <atomic>
#include <type_traits>
#include <cstring>

namespace heisenberg {
namespace {
int depth(AVPixelFormat format) {
    auto desc = av_pix_fmt_desc_get(format);
    return desc && desc->nb_components ? desc->comp[0].depth : 0;
}

void mastering(MasteringDisplay& out, const uint8_t* data, size_t size) {
    AVMasteringDisplayMetadata m{};
    if (size < sizeof(m)) {
        return;
    }
    std::memcpy(&m, data, sizeof(m));
    if (m.has_luminance) {
        if (m.min_luminance.den) {
            out.minNits = av_q2d(m.min_luminance);
        }
        if (m.max_luminance.den && m.max_luminance.num) {
            out.maxNits = av_q2d(m.max_luminance);
        }
    }
    if (m.has_primaries) {
        std::array<double, 8> xy{};
        for (int i = 0; i < 8; ++i) {
            auto q = i < 6 ? m.display_primaries[i / 2][i % 2] : m.white_point[i % 2];
            if (!q.den) {
                return;
            }
            xy[i] = av_q2d(q);
        }
        out.chromaticities = xy;
    }
}

void light(MasteringDisplay& out, const uint8_t* data, size_t size) {
    AVContentLightMetadata m{};
    if (size < sizeof(m)) {
        return;
    }
    std::memcpy(&m, data, sizeof(m));
    if (m.MaxCLL) {
        out.maxCll = m.MaxCLL;
    }
    if (m.MaxFALL) {
        out.maxFall = m.MaxFALL;
    }
}
} // namespace

StreamColor streamColor(const AVCodecParameters& p) {
    StreamColor result;
    auto& s = result.spec;
    s.colorPrimaries = p.color_primaries;
    s.colorTransfer = p.color_trc;
    s.colorRange = p.color_range;
    s.colorSpace = p.color_space;
    s.chromaLocation = p.chroma_location;
    s.format = s.softwareFormat = static_cast<AVPixelFormat>(p.format);
    s.bitDepth = p.bits_per_raw_sample > 0 ? p.bits_per_raw_sample : depth(s.format);
    for (int i = 0; i < p.nb_coded_side_data; ++i) {
        const auto& d = p.coded_side_data[i];
        switch (d.type) {
        case AV_PKT_DATA_MASTERING_DISPLAY_METADATA:
            mastering(result.mastering, d.data, d.size);
            break;
        case AV_PKT_DATA_CONTENT_LIGHT_LEVEL:
            light(result.mastering, d.data, d.size);
            break;
        case AV_PKT_DATA_DYNAMIC_HDR10_PLUS:
            result.hdr10Plus = true;
            break;
        case AV_PKT_DATA_DOVI_CONF:
            result.dolbyVision = true;
            if (d.size >= sizeof(AVDOVIDecoderConfigurationRecord)) {
                AVDOVIDecoderConfigurationRecord config{};
                std::memcpy(&config, d.data, sizeof(config));
                if (config.bl_present_flag) {
                    result.baseCompatibility = config.dv_bl_signal_compatibility_id;
                }
            }
            break;
        default:
            break;
        }
    }
    return result;
}

void describePixels(VideoSpec& s, const AVFrame& f) {
    s.softwareFormat = f.hw_frames_ctx
                           ? reinterpret_cast<const AVHWFramesContext*>(f.hw_frames_ctx->data)->sw_format
                           : s.format;
    s.bitDepth = depth(s.softwareFormat);
}

FrameColor resolveFrameColor(AVFrame& f, const StreamColor& defaults, int stream, uint64_t generation) {
    static std::atomic<uint64_t> ids{};
    FrameColor result;
    result.defaults = defaults;
    result.stream = stream;
    result.generation = generation;
    result.identity = ++ids;
    result.sourcePts = f.pts;
    auto& s = result.original;
    s.format = static_cast<AVPixelFormat>(f.format);
    describePixels(s, f);
    const auto merge = [](auto& field, auto fallback, auto unspecified, auto count) {
        auto original = field;
        auto valid = [&](auto value) {
            if (value == unspecified || int(value) < 0 || value >= count) {
                return false;
            }
            if constexpr (std::is_same_v<decltype(value), AVColorPrimaries>) {
                return value != AVCOL_PRI_RESERVED0 && value != AVCOL_PRI_RESERVED;
            }
            if constexpr (std::is_same_v<decltype(value), AVColorTransferCharacteristic>) {
                return value != AVCOL_TRC_RESERVED0 && value != AVCOL_TRC_RESERVED;
            }
            if constexpr (std::is_same_v<decltype(value), AVColorSpace>) {
                return value != AVCOL_SPC_RESERVED;
            }
            return true;
        };
        if (!valid(field)) {
            field = valid(fallback) ? fallback : unspecified;
        }
        return original;
    };
    const auto& d = defaults.spec;
    s.colorPrimaries = merge(f.color_primaries, d.colorPrimaries, AVCOL_PRI_UNSPECIFIED, AVCOL_PRI_NB);
    s.colorTransfer = merge(f.color_trc, d.colorTransfer, AVCOL_TRC_UNSPECIFIED, AVCOL_TRC_NB);
    s.colorRange = merge(f.color_range, d.colorRange, AVCOL_RANGE_UNSPECIFIED, AVCOL_RANGE_NB);
    s.colorSpace = merge(f.colorspace, d.colorSpace, AVCOL_SPC_UNSPECIFIED, AVCOL_SPC_NB);
    s.chromaLocation = merge(f.chroma_location, d.chromaLocation, AVCHROMA_LOC_UNSPECIFIED, AVCHROMA_LOC_NB);
    result.mastering = defaults.mastering;
    for (int i = 0; i < f.nb_side_data; ++i) {
        const auto& item = *f.side_data[i];
        auto save = [&](DynamicFormat format) {
            result.dynamic.push_back({format, {item.data, item.data + item.size}});
        };
        switch (item.type) {
        case AV_FRAME_DATA_MASTERING_DISPLAY_METADATA:
            mastering(result.mastering, item.data, item.size);
            break;
        case AV_FRAME_DATA_CONTENT_LIGHT_LEVEL:
            light(result.mastering, item.data, item.size);
            break;
        case AV_FRAME_DATA_DYNAMIC_HDR_PLUS:
            save(DynamicFormat::Hdr10Plus);
            break;
        case AV_FRAME_DATA_DYNAMIC_HDR_VIVID:
            save(DynamicFormat::Vivid);
            break;
        case AV_FRAME_DATA_DOVI_RPU_BUFFER:
            save(DynamicFormat::DolbyRpu);
            break;
        case AV_FRAME_DATA_DOVI_METADATA:
            save(DynamicFormat::DolbyMetadata);
            break;
        default:
            break;
        }
    }
    return result;
}
} // namespace heisenberg
