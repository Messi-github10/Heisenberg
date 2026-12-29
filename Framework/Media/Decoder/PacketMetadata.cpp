#include "PacketMetadata.hpp"
#include <Common/Packet.hpp>
#include <array>
#include <cstring>
#include <span>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace heisenberg::decoder {
namespace {
using Bytes = std::span<const uint8_t>;
constexpr unsigned plus = 1, vivid = 2, dolby = 4;
// Addresses of process-lifetime tokens. No decoder frame or packet memory is
// borrowed, and retries, reordering, seek and flush require no timestamp map.
std::array<unsigned, 8> presence{0, 1, 2, 3, 4, 5, 6, 7};

struct AccessUnit {
    unsigned flags{};
    bool picture{};

    bool sei(Bytes nal) {
        // Skip emulation-prevention bytes while parsing bounded SEI headers.
        // Only inspect the T.35 identifier. FFmpeg owns the payload parser.
        size_t pos = 0;
        int zeros = 0;
        auto next = [&]() -> int {
            if (pos >= nal.size()) {
                return -1;
            }
            if (zeros >= 2 && nal[pos] == 3) {
                ++pos;
                zeros = 0;
                if (pos == nal.size()) {
                    return -1;
                }
            }
            const uint8_t b = nal[pos++];
            zeros = b == 0 ? zeros + 1 : 0;
            return b;
        };
        auto number = [&](size_t& value) {
            int octet;
            do {
                octet = next();
                if (octet < 0) {
                    return false;
                }
                value += size_t(octet);
                if (value > INT_MAX) {
                    return false;
                }
            } while (octet == 255);
            return true;
        };
        while (pos < nal.size()) {
            // 0x80 may also be an SEI payload type. It terminates the RBSP
            // only when the remaining bytes are Annex B trailing zeros.
            if (nal[pos] == 0x80) {
                size_t tail = pos + 1;
                while (tail < nal.size() && nal[tail] == 0) {
                    ++tail;
                }
                if (tail == nal.size()) {
                    break;
                }
            }
            size_t kind = 0, length = 0;
            if (!number(kind) || !number(length) || length > nal.size() - pos) {
                return false;
            }
            std::array<uint8_t, 7> prefix{};
            for (size_t i = 0; i < length; ++i) {
                int value = next();
                if (value < 0) {
                    return false;
                }
                if (i < prefix.size()) {
                    prefix[i] = uint8_t(value);
                }
            }
            if (kind != 4) {
                continue;
            }
            if (length > 6 && prefix[0] == 0xb5 && prefix[1] == 0 && prefix[2] == 0x3c && prefix[3] == 0 &&
                prefix[4] == 1 && prefix[5] == 4) {
                flags |= plus;
            }
            if (length > 7 && prefix == std::array<uint8_t, 7>{0xb5, 0, 0x3b, 0, 0, 8, 0}) {
                flags |= dolby;
            }
            if (length > 5 && prefix[0] == 0x26 && prefix[1] == 0 && prefix[2] == 4 && prefix[3] == 0 &&
                prefix[4] == 5) {
                flags |= vivid;
            }
        }
        return true;
    }

    bool nal(Bytes data, bool hevc) {
        if (data.size() < (hevc ? 2u : 1u)) {
            return false;
        }
        const int type = hevc ? (data[0] >> 1) & 63 : data[0] & 31;
        picture |= hevc ? type <= 31 : type >= 1 && type <= 5;
        if (hevc && type == 62) {
            flags |= dolby;
        }
        if (hevc ? type == 39 || type == 40 : type == 6) {
            return sei(data.subspan(hevc ? 2 : 1));
        }
        return true;
    }

    bool parse(const AVCodecContext& ctx, Bytes packet) {
        const bool hevc = ctx.codec_id == AV_CODEC_ID_HEVC;
        if (!hevc && ctx.codec_id != AV_CODEC_ID_H264) {
            return false;
        }
        const int offset = hevc ? 21 : 4;
        if (ctx.extradata_size > offset && ctx.extradata[0] == 1) {
            const int width = (ctx.extradata[offset] & 3) + 1;
            while (!packet.empty()) {
                if (packet.size() < size_t(width)) {
                    return false;
                }
                uint32_t length = 0;
                for (int i = 0; i < width; ++i) {
                    length = (length << 8) | packet[i];
                }
                packet = packet.subspan(width);
                if (length > packet.size() || !nal(packet.first(length), hevc)) {
                    return false;
                }
                packet = packet.subspan(length);
            }
        } else {
            // Annex B access units can mix three- and four-byte start codes.
            size_t start = 0;
            for (size_t i = 2; i < packet.size(); ++i) {
                if (packet[i] != 1 || packet[i - 1] || packet[i - 2]) {
                    continue;
                }
                if (start && i >= start + 2 && !nal(packet.subspan(start, i - 2 - start), hevc)) {
                    return false;
                }
                start = i + 1;
            }
            if (!start || !nal(packet.subspan(start), hevc)) {
                return false;
            }
        }
        return picture;
    }
};
} // namespace

void trackPacketMetadata(AVCodecContext& ctx) {
    if (ctx.codec_id == AV_CODEC_ID_HEVC || ctx.codec_id == AV_CODEC_ID_H264) {
        ctx.flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    }
}

int sendWithMetadata(AVCodecContext& ctx, AVPacket& avpkt, const Packet& packet) {
    AccessUnit unit;
    for (const auto& data : packet.sideData) {
        auto type = static_cast<AVPacketSideDataType>(data.type);
        if (type == AV_PKT_DATA_DYNAMIC_HDR10_PLUS) {
            unit.flags |= plus;
        }
        auto* copy = av_packet_new_side_data(&avpkt, type, data.data.size());
        if (!copy) {
            av_packet_free_side_data(&avpkt);
            return AVERROR(ENOMEM);
        }
        if (!data.data.empty()) {
            std::memcpy(copy, data.data.data(), data.data.size());
        }
    }
    if ((ctx.flags & AV_CODEC_FLAG_COPY_OPAQUE) && unit.parse(ctx, {avpkt.data, size_t(avpkt.size)})) {
        avpkt.opaque = &presence[unit.flags];
    }
    const int result = avcodec_send_packet(&ctx, &avpkt);
    av_packet_free_side_data(&avpkt);
    return result;
}

void discardStaleHints(AVFrame& frame) {
    for (auto& flags : presence) {
        if (frame.opaque != &flags) {
            continue;
        }
        frame.opaque = nullptr;
        if (!(flags & plus)) {
            av_frame_remove_side_data(&frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
        }
        if (!(flags & vivid)) {
            av_frame_remove_side_data(&frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID);
        }
        if (!(flags & dolby)) {
            av_frame_remove_side_data(&frame, AV_FRAME_DATA_DOVI_METADATA);
            av_frame_remove_side_data(&frame, AV_FRAME_DATA_DOVI_RPU_BUFFER);
        }
        return;
    }
    // Other codecs or incomplete access units: keep FFmpeg's evidence.
}
} // namespace heisenberg::decoder
