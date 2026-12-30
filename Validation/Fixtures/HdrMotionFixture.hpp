#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
#include <libavutil/intreadwrite.h>
}
#include <gtest/gtest.h>
#include <cstring>
#include <memory>
#include <vector>

// Test-only registered ITU-T T.35 prefix SEI. Insert independent markers
// by display timestamp so a decoder-order substitution cannot pass this test.
namespace hdr_fixture {
inline void
writeMarked(const std::string& destination, int base, const char* fixture = PQ_MOTION, bool vivid = false) {
    AVFormatContext* source = nullptr;
    ASSERT_GE(avformat_open_input(&source, fixture, nullptr, nullptr), 0);
    std::shared_ptr<AVFormatContext> input(source, [](auto* p) { avformat_close_input(&p); });
    ASSERT_GE(avformat_find_stream_info(source, nullptr), 0);
    auto* in = source->streams[0];
    ASSERT_EQ(in->codecpar->codec_id, AV_CODEC_ID_HEVC);
    ASSERT_GT(in->codecpar->extradata_size, 21);
    ASSERT_EQ(in->codecpar->extradata[21] & 3, 3);
    AVFormatContext* output = nullptr;
    ASSERT_GE(avformat_alloc_output_context2(&output, nullptr, "mp4", destination.c_str()), 0);
    std::shared_ptr<AVFormatContext> file(output, [](auto* p) {
        if (p->pb) {
            avio_closep(&p->pb);
        }
        avformat_free_context(p);
    });
    auto* out = avformat_new_stream(output, nullptr);
    ASSERT_TRUE(out);
    ASSERT_GE(avcodec_parameters_copy(out->codecpar, in->codecpar), 0);
    out->time_base = in->time_base;
    ASSERT_GE(avio_open(&output->pb, destination.c_str(), AVIO_FLAG_WRITE), 0);
    ASSERT_GE(avformat_write_header(output, nullptr), 0);
    auto pkt = std::shared_ptr<AVPacket>(av_packet_alloc(), [](auto* p) { av_packet_free(&p); });
    int packets = 0;
    bool reordered = false;
    while (av_read_frame(source, pkt.get()) == 0) {
        ASSERT_EQ(pkt->stream_index, 0);
        ASSERT_NE(pkt->pts, AV_NOPTS_VALUE);
        const auto index = int(av_rescale_q(pkt->pts, in->time_base, {1, 24}));
        ASSERT_GE(index, 0);
        ASSERT_LT(index, 6);
        reordered |= index != packets;
        if (index != 2) {
            std::vector<uint8_t> rbsp;
            if (vivid) {
                // T/UWA 005.1, one window. Four unsigned 12-bit MaxRGB
                // fields and no tone curve or saturation mapping parameters.
                const unsigned peak = base + index;
                ASSERT_LT(peak, 4096u);
                rbsp = {4, 13, 0x26, 0, 4, 0, 5, 1, 0x00, 0x04, 0x00, 0x01, uint8_t(peak >> 8), uint8_t(peak),
                        0};
            } else {
                auto marker = std::shared_ptr<AVDynamicHDRPlus>(av_dynamic_hdr_plus_alloc(nullptr), av_free);
                ASSERT_TRUE(marker);
                marker->num_windows = 1;
                marker->targeted_system_display_maximum_luminance = {base + index, 1};
                auto& win = marker->params[0];
                for (auto& value : win.maxscl) {
                    value = {1, 2};
                }
                win.average_maxrgb = {1, 4};
                win.fraction_bright_pixels = {0, 1};
                uint8_t* bytes = nullptr;
                size_t count = 0;
                ASSERT_GE(av_dynamic_hdr_plus_to_t35(marker.get(), &bytes, &count), 0);
                auto owned = std::shared_ptr<uint8_t>(bytes, av_free);
                ASSERT_LT(count, 249u);
                rbsp = {4, uint8_t(count + 6), 0xb5, 0, 0x3c, 0, 1, 4};
                rbsp.insert(rbsp.end(), bytes, bytes + count);
            }
            rbsp.push_back(0x80);
            std::vector<uint8_t> nal{0, 0, 0, 0, 0x4e, 1};
            int zeros = 0;
            for (auto byte : rbsp) {
                if (zeros >= 2 && byte <= 3) {
                    nal.push_back(3);
                    zeros = 0;
                }
                nal.push_back(byte);
                zeros = byte == 0 ? zeros + 1 : 0;
            }
            AV_WB32(nal.data(), uint32_t(nal.size() - 4));
            size_t pos = 0;
            while (pos + 6 <= size_t(pkt->size) && ((pkt->data[pos + 4] >> 1) & 63) > 31) {
                pos += size_t(AV_RB32(pkt->data + pos)) + 4;
            }
            ASSERT_LT(pos, size_t(pkt->size));
            const int old = pkt->size;
            ASSERT_GE(av_packet_make_writable(pkt.get()), 0);
            ASSERT_GE(av_grow_packet(pkt.get(), int(nal.size())), 0);
            std::memmove(pkt->data + pos + nal.size(), pkt->data + pos, old - pos);
            std::memcpy(pkt->data + pos, nal.data(), nal.size());
        }
        av_packet_rescale_ts(pkt.get(), in->time_base, out->time_base);
        ASSERT_GE(av_interleaved_write_frame(output, pkt.get()), 0);
        ++packets;
    }
    ASSERT_EQ(packets, 6);
    if (std::strcmp(fixture, PQ_MOTION) != 0) {
        EXPECT_TRUE(reordered);
    }
    ASSERT_GE(av_write_trailer(output), 0);
}
} // namespace hdr_fixture
