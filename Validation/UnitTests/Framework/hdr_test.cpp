#include "HdrMotionFixture.hpp"
#include <Media/Graphics/GraphicSource.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <Models/ProjectCodec.hpp>
#include <Export/Configuration/EncoderSelection.hpp>
#include <RenderEngine/ColorManagement/Mapping/ToneMapping.hpp>
#include <Export/ExportEngine.hpp>
#include <Media/MediaSource/MediaSourceFactory.hpp>
#include <Media/MediaSource/VideoFrameCache.hpp>
#include <RenderEngine/RenderEngine.hpp>
#include <RenderEngine/ColorManagement/Input/InputTransform.hpp>
#include <Media/Encoder/VideoEncoder.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>
#include <RenderEngine/ColorManagement/Core/ColorConfiguration.hpp>
#include <RenderEngine/ColorManagement/DynamicMetadata/MetadataResolver.hpp>
#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>
#include <gtest/gtest.h>
#include <filesystem>
#include <cmath>
#include <cstdlib>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/mastering_display_metadata.h>
}

namespace {
using namespace heisenberg;
using namespace heisenberg::renderer;
namespace fs = std::filesystem;

TEST(HdrTest, StreamMergeAndFrameIdentity) {
    StreamColor stream;
    stream.spec.colorPrimaries = AVCOL_PRI_BT2020;
    stream.spec.colorTransfer = AVCOL_TRC_SMPTE2084;
    stream.mastering.maxCll = 800;
    auto make = [] {
        std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
        frame->format = AV_PIX_FMT_YUV420P10LE;
        frame->width = frame->height = 64;
        av_frame_get_buffer(frame.get(), 32);
        return frame;
    };
    auto raw = make();
    raw->color_trc = AVCOL_TRC_ARIB_STD_B67;
    av_frame_new_side_data(raw.get(), AV_FRAME_DATA_DYNAMIC_HDR_VIVID, 1)->data[0] = 42;
    auto first = VideoFrame::decoded(raw, stream, 2, 3);
    auto second = VideoFrame::decoded(make(), stream, 2, 4);
    EXPECT_EQ(first->spec().colorTransfer, AVCOL_TRC_ARIB_STD_B67);
    EXPECT_EQ(first->spec().bitDepth, 10);
    EXPECT_EQ(first->sourceColor()->original.colorPrimaries, AVCOL_PRI_UNSPECIFIED);
    EXPECT_EQ(first->spec().colorPrimaries, AVCOL_PRI_BT2020);
    EXPECT_EQ(first->clone()->withPosition(72)->sourceColor()->dynamic.at(0).data.at(0), 42);
    EXPECT_EQ(second->sourceColor()->generation, 4);
    EXPECT_NE(first->sourceColor()->identity, second->sourceColor()->identity);
    EXPECT_TRUE(second->sourceColor()->dynamic.empty());
    EXPECT_EQ(second->sourceColor()->mastering.maxCll, 800);
    EXPECT_EQ(second->spec().colorTransfer, AVCOL_TRC_SMPTE2084);
    auto project = newProjectColorSettings();
    project.video.inputs["media"].range = AVCOL_RANGE_JPEG;
    project.video.inputs["media"].matrix = AVCOL_SPC_BT2020_NCL;
    ColorSettings saved;
    ASSERT_TRUE(decodeColorSettings(encodeColorSettings(project), saved));
    ASSERT_EQ(saved, project);
    color::ColorConfiguration config;
    auto layer = color::resolveLayer(config, *second, &saved, "media", ClipType::Video);
    EXPECT_EQ(layer.selection.origins.range, color::FieldOrigin::Override);
    EXPECT_EQ(layer.selection.origins.matrix, color::FieldOrigin::Override);
    EXPECT_EQ(layer.selection.origins.primaries, color::FieldOrigin::Stream);
    EXPECT_EQ(layer.selection.origins.transfer, color::FieldOrigin::Stream);
    EXPECT_EQ(layer.selection.origins.chroma, color::FieldOrigin::Missing);
    const auto conflict = color::resolveLayer(config, *first, &saved, "media", ClipType::Video);
    EXPECT_EQ(conflict.selection.origins.transfer, color::FieldOrigin::Frame);
    for (auto reason : {color::InputIssue::ConflictingTags, color::InputIssue::BaseLayerOnly}) {
        EXPECT_TRUE(std::ranges::any_of(conflict.selection.warnings, [&](const auto& issue) {
            return issue.reason == reason;
        }));
    }
    EXPECT_EQ(layer.pixels->color_range, AVCOL_RANGE_JPEG);
    EXPECT_EQ(layer.pixels->colorspace, AVCOL_SPC_BT2020_NCL);
    EXPECT_EQ(layer.pixels->color_trc, AVCOL_TRC_SMPTE2084);
    EXPECT_EQ(second->get()->color_range, AVCOL_RANGE_UNSPECIFIED);
    auto invalid = make();
    invalid->color_trc = AVCOL_TRC_RESERVED;
    auto invalidFrame = VideoFrame::decoded(invalid, stream, 2, 5);
    auto corrected = color::resolveLayer(config, *invalidFrame, &saved, "media", ClipType::Video);
    EXPECT_EQ(corrected.selection.origins.transfer, color::FieldOrigin::Stream);
    EXPECT_EQ(corrected.selection.observedMetadata.colorTransfer, AVCOL_TRC_SMPTE2084);
    EXPECT_EQ(invalidFrame->sourceColor()->original.colorTransfer, AVCOL_TRC_RESERVED);
    EXPECT_TRUE(std::ranges::any_of(corrected.selection.warnings, [](const auto& issue) {
        return issue.reason == color::InputIssue::ConflictingTags;
    }));
    stream.dolbyVision = true;
    auto dolby = VideoFrame::decoded(make(), stream, 2, 5);
    EXPECT_THROW(color::resolveLayer(config, *dolby, &saved, "media", ClipType::Video), std::runtime_error);
    saved.video.inputs["media"].transfer = AVCOL_TRC_SMPTE2084;
    EXPECT_THROW(color::resolveLayer(config, *dolby, &saved, "media", ClipType::Video), std::runtime_error);
    stream.baseCompatibility = 1;
    auto compatible = VideoFrame::decoded(make(), stream, 2, 6);
    EXPECT_NO_THROW(color::resolveLayer(config, *compatible, &saved, "media", ClipType::Video));
    EXPECT_THROW(
        color::resolveLayer(config, *compatible, &saved, "media", ClipType::Video, "Camera Rec.709"),
        std::runtime_error
    );
    stream.dolbyVision = false;
    stream.hdr10Plus = true;
    stream.spec.colorTransfer = AVCOL_TRC_UNSPECIFIED;
    auto missing = VideoFrame::decoded(make(), stream, 2, 7);
    auto effective = color::resolveLayer(config, *missing, &saved, "media", ClipType::Video);
    EXPECT_EQ(effective.selection.colorSpace, "Rec.2100-PQ - Display");
    EXPECT_EQ(missing->spec().colorTransfer, AVCOL_TRC_UNSPECIFIED);
    stream.spec.colorTransfer = AVCOL_TRC_SMPTE2084;
    auto plus = VideoFrame::decoded(make(), stream, 2, 8);
    saved.video.inputs["media"].transfer = AVCOL_TRC_BT709;
    EXPECT_THROW(color::resolveLayer(config, *plus, &saved, "media", ClipType::Video), std::runtime_error);
}

TEST(HdrTest, StreamAndFrameMasteringFieldsMergeIndependentlyOfDolbyCompatibility) {
    auto defaults = std::shared_ptr<AVCodecParameters>(avcodec_parameters_alloc(), [](auto* p) {
        avcodec_parameters_free(&p);
    });
    ASSERT_TRUE(defaults);
    auto& p = *defaults;
    p.color_primaries = AVCOL_PRI_BT2020;
    p.color_trc = AVCOL_TRC_SMPTE2084;
    size_t size{};
    auto* config = av_dovi_alloc(&size);
    ASSERT_TRUE(config);
    config->bl_present_flag = 0;
    config->dv_bl_signal_compatibility_id = 1;
    ASSERT_TRUE(av_packet_side_data_add(
        &p.coded_side_data, &p.nb_coded_side_data, AV_PKT_DATA_DOVI_CONF, config, size, 0
    ));
    auto* mastering = av_mastering_display_metadata_alloc_size(&size);
    ASSERT_TRUE(mastering);
    mastering->has_primaries = mastering->has_luminance = 1;
    for (auto& point : mastering->display_primaries) {
        point[0] = {31, 100};
        point[1] = {33, 100};
    }
    mastering->white_point[0] = {3127, 10000};
    mastering->white_point[1] = {329, 1000};
    mastering->min_luminance = {1, 200};
    mastering->max_luminance = {1000, 1};
    ASSERT_TRUE(av_packet_side_data_add(
        &p.coded_side_data, &p.nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA, mastering, size, 0
    ));
    auto stream = streamColor(p);
    ASSERT_TRUE(stream.dolbyVision);
    EXPECT_EQ(stream.baseCompatibility, -1);
    config->bl_present_flag = 1;
    stream = streamColor(p);
    EXPECT_EQ(stream.baseCompatibility, 1);
    ASSERT_TRUE(stream.mastering.chromaticities);
    EXPECT_DOUBLE_EQ((*stream.mastering.chromaticities)[6], 0.3127);
    auto raw = VideoEncoder::reserveInput(64, 64, false, VideoStandard::Pq);
    auto* patch = av_mastering_display_metadata_create_side_data(raw.get());
    ASSERT_TRUE(patch);
    patch->has_luminance = patch->has_primaries = 1;
    patch->display_primaries[0][0] = {0, 0}; // incomplete coordinates must not mask valid luminance
    patch->min_luminance = {0, 0};
    patch->max_luminance = {4000, 1};
    auto* light = av_content_light_metadata_create_side_data(raw.get());
    ASSERT_TRUE(light);
    light->MaxCLL = 900;
    light->MaxFALL = 0;
    auto frame = VideoFrame::decoded(raw, stream, 1, 7);
    auto& merged = frame->sourceColor()->mastering;
    EXPECT_EQ(merged.chromaticities, stream.mastering.chromaticities);
    EXPECT_EQ(merged.minNits, 0.005);
    EXPECT_EQ(merged.maxNits, 4000);
    EXPECT_EQ(merged.maxCll, 900);
    EXPECT_FALSE(merged.maxFall);
    EXPECT_EQ(stream.mastering.maxNits, 1000);
    auto next =
        VideoFrame::decoded(VideoEncoder::reserveInput(64, 64, false, VideoStandard::Pq), stream, 1, 7);
    EXPECT_EQ(next->sourceColor()->mastering, stream.mastering);
}

TEST(HdrTest, RepeatedAndReverseCacheLookupsIsolatePerFrameHints) {
    using namespace media_source;
    StreamColor defaults;
    defaults.spec.colorTransfer = AVCOL_TRC_SMPTE2084;
    VideoFrameCache cache[2];
    for (int stream = 0; stream < 2; ++stream) {
        for (int i = 0; i < 5; ++i) {
            auto f = std::shared_ptr<AVFrame>(av_frame_alloc(), [](auto* p) { av_frame_free(&p); });
            f->pts = i;
            f->width = f->height = 32;
            f->format = AV_PIX_FMT_YUV420P10LE;
            ASSERT_EQ(av_frame_get_buffer(f.get(), 32), 0);
            if (i != 2) {
                auto* marker = av_frame_new_side_data(
                    f.get(), stream ? AV_FRAME_DATA_DYNAMIC_HDR_VIVID : AV_FRAME_DATA_DYNAMIC_HDR_PLUS, 1
                );
                ASSERT_NE(marker, nullptr);
                marker->data[0] = uint8_t(10 * stream + i);
            }
            auto image = VideoFrame::decoded(f, defaults, stream, 1);
            cache[stream].insert({image, {i, {1, 24}}, {i + 1, {1, 24}}}, 5);
        }
    }
    uint64_t generation = 1;
    std::shared_ptr<VideoFrame> previous;
    for (int frame : {0, 3, 4, 3, 2, 1, 0, 0, 2, 4}) {
        ++generation;
        for (int stream = 0; stream < 2; ++stream) {
            auto sample = cache[stream].find({frame, {1, 24}});
            ASSERT_TRUE(sample.frame);
            ASSERT_EQ(sample.frame->sourceColor()->generation, 1);
            sample.frame->bindSource(100 + stream, generation);
            auto info = sample.frame->sourceColor();
            EXPECT_EQ(info->stream, stream);
            EXPECT_EQ(info->sourceVersion, 100 + stream);
            EXPECT_EQ(info->sourcePts, frame);
            EXPECT_EQ(info->generation, generation);
            ASSERT_EQ(info->dynamic.size(), frame == 2 ? 0 : 1);
            if (frame != 2) {
                EXPECT_EQ(info->dynamic[0].format, stream ? DynamicFormat::Vivid : DynamicFormat::Hdr10Plus);
                EXPECT_EQ(info->dynamic[0].data.at(0), 10 * stream + frame);
            }
            if (previous && !stream) {
                EXPECT_EQ(previous->sourceColor()->generation, generation - 1);
            }
            previous = sample.frame;
        }
    }
}

TEST(HdrTest, DisplayReferenceUnitsAndFixedPolicy) {
    color::ColorConfiguration config;
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    settings.video.standard = HdrStandard::Hlg;
    settings.video.referenceWhite = 220;
    ColorSettings reopened;
    ASSERT_TRUE(decodeColorSettings(encodeColorSettings(settings), reopened));
    EXPECT_EQ(settings, reopened);
    EXPECT_TRUE(color::videoOutput(settings, true).video.enabled);
    EXPECT_FALSE(color::videoOutput(ColorSettings{}, true).video.enabled);
    auto white = std::shared_ptr<AVFrame>(av_frame_alloc(), [](auto* p) { av_frame_free(&p); });
    white->format = AV_PIX_FMT_RGBA;
    white->color_primaries = AVCOL_PRI_BT709;
    white->color_trc = AVCOL_TRC_IEC61966_2_1;
    auto frame = VideoFrame::wrap(white);
    for (auto type : {ClipType::Video, ClipType::Image, ClipType::Text, ClipType::Subtitle}) {
        auto input = color::resolveLayer(config, *frame, &settings, "white", type);
        EXPECT_DOUBLE_EQ(input.gain, type == ClipType::Video ? 1. : 2.2);
    }
    auto aces = settings;
    aces.exportOutput.view = color::kAcesOutputView;
    EXPECT_FALSE(color::videoOutput(aces, false).video.enabled);
    VideoSpec spec;
    spec.colorPrimaries = AVCOL_PRI_BT2020;
    spec.bitDepth = 10;
    spec.colorTransfer = AVCOL_TRC_BT2020_10;
    auto sdr = config.resolveInput(spec);
    EXPECT_NE(sdr.colorSpace, "Rec.2100-PQ - Display");
    EXPECT_NO_THROW(config.processor(sdr.colorSpace, color::kWorkingSpace));
    for (float level : {0.75f, 1.f}) {
        float pixel[]{level, level, level, 0.5f};
        config.processor("Rec.2100-HLG - Display", color::kWorkingSpace).applyRGBA(pixel, 1);
        const float expected = level == 1.f ? 10.f : 2.03f;
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(pixel[c], expected, expected * 0.01f);
        }
        EXPECT_FLOAT_EQ(pixel[3], 0.5f);
    }
    for (double nits : {100., 203., 1000., 4000.}) {
        auto y = std::pow(nits / 10000, 2610. / 16384);
        float pq = float(std::pow((3424. / 4096 + 2413. / 128 * y) / (1 + 2392. / 128 * y), 2523. / 32));
        float pixel[]{pq, pq, pq, 0.5f};
        config.processor("Rec.2100-PQ - Display", color::kWorkingSpace).applyRGBA(pixel, 1);
        config.processor(color::kWorkingSpace, color::kLinearVideo, color::kWorkingToNorm)
            .applyRGBA(pixel, 1);
        for (int i = 0; i < 3; ++i) {
            EXPECT_NEAR(pixel[i] * 203, nits, nits * 0.01);
        }
        EXPECT_FLOAT_EQ(pixel[3], 0.5f);
    }
}

TEST(HdrTest, SplinePreservesMidtonesAndSeparatesHighlights) {
    for (float peak : {80.f, 100.f, 400.f, 1000.f, 4000.f, 9999.f, 10000.f}) {
        std::vector<float> steps(10001);
        for (size_t i = 0; i < steps.size(); ++i) {
            steps[i] = float(i);
        }
        color::mapDisplaySpline(steps.data(), steps.size(), 10000, peak);
        for (size_t i = 1; i < steps.size(); ++i) {
            ASSERT_GT(steps[i], steps[i - 1]) << i << " peak " << peak;
            if (i <= peak * .82f) {
                ASSERT_FLOAT_EQ(steps[i], float(i));
            }
        }
        EXPECT_NEAR(steps.back(), peak, 0.001f);
    }
}

TEST(HdrTest, TenBitPacking) {
    constexpr int w = 878, h = 8;
    std::vector<float> data(w * h * 4, 1);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            for (int i = 0; i < 3; ++i) {
                data[(y * w + x) * 4 + i] = float(std::min(x, 876)) / 876;
            }
        }
    }
    AVFrame rgb{};
    rgb.width = w;
    rgb.height = h;
    rgb.format = AV_PIX_FMT_RGBAF32;
    rgb.linesize[0] = w * 16;
    rgb.data[0] = reinterpret_cast<uint8_t*>(data.data());
    PlaceboConverter converter;
    for (bool p010 : {false, true}) {
        auto dst = VideoEncoder::reserveInput(w, h, p010, VideoStandard::Pq);
        converter.convert(rgb, *dst);
        int maxError = 0, padding = 0;
        for (int i = 0; i < (p010 ? 2 : 3); ++i) {
            for (int y = 0; y < (i ? h / 2 : h); ++y) {
                auto row = reinterpret_cast<uint16_t*>(dst->data[i] + y * dst->linesize[i]);
                for (int x = 0; x < (i && !p010 ? w / 2 : w); ++x) {
                    if (!i && x > 0 && x <= 876) {
                        ASSERT_GT(row[x], row[x - 1]) << "Merged codes at " << x;
                    }
                    padding += p010 && (row[x] & 63);
                    maxError = std::max(
                        maxError, std::abs((row[x] >> (p010 ? 6 : 0)) - (i ? 512 : 64 + std::min(x, 876)))
                    );
                }
            }
        }
        auto words = reinterpret_cast<const uint16_t*>(dst->data[0]);
        EXPECT_EQ(words[0] >> (p010 ? 6 : 0), 64);
        EXPECT_EQ(words[876] >> (p010 ? 6 : 0), 940);
        EXPECT_LE(maxError, 1);
        EXPECT_EQ(padding, 0);
        std::cout << "Packed " << (p010 ? "P010" : "YUV420P10") << " 877 levels max error " << maxError
                  << " padding errors " << padding << '\n';
    }
}

TEST(HdrTest, TenBitChromaAveragesEachBlockBeforeQuantizingAndInterleaving) {
    // Two independent 2x2 blocks, one red-biased, one blue-biased.
    // Vary all four positions so nearest, shifted or U/V-swapped reads fail.
    constexpr int w = 4, h = 2;
    std::array<std::array<float, 4>, w * h> rgba{
        {{1, 0, 0, 1},
         {1, .25f, .125f, 1},
         {0, 0, 1, 1},
         {.125f, .75f, 1, 1},
         {.75f, .5f, 0, 1},
         {.25f, .25f, .5f, 1},
         {.125f, 0, .5f, 1},
         {.5f, .25f, .75f, 1}}
    };
    AVFrame rgb{};
    rgb.format = AV_PIX_FMT_RGBAF32;
    rgb.width = w;
    rgb.height = h;
    rgb.linesize[0] = w * sizeof(rgba[0]);
    rgb.data[0] = reinterpret_cast<uint8_t*>(rgba.data());
    PlaceboConverter converter;
    std::vector<int> reference;
    for (auto standard : {VideoStandard::Pq, VideoStandard::Hlg}) {
        for (bool p010 : {false, true}) {
            auto dst = VideoEncoder::reserveInput(w, h, p010, standard);
            converter.convert(rgb, *dst);
            std::vector<int> codes;
            auto sample = [&](int p, int x, int y) {
                const auto value = reinterpret_cast<const uint16_t*>(dst->data[p] + y * dst->linesize[p])[x];
                if (p010) {
                    EXPECT_EQ(value & 63, 0);
                }
                const int code = value >> (p010 ? 6 : 0);
                codes.push_back(code);
                return code;
            };
            for (int block : {0, 1}) {
                double cb = 0, cr = 0;
                for (int y = 0; y < 2; ++y) {
                    for (int x = 2 * block; x < 2 * block + 2; ++x) {
                        auto c = rgba[w * y + x];
                        const double luma = .2627 * c[0] + .6780 * c[1] + .0593 * c[2];
                        EXPECT_NEAR(sample(0, x, y), std::round(64 + 876 * luma), 1);
                        cb += (c[2] - luma) / 1.8814;
                        cr += (c[0] - luma) / 1.4746;
                    }
                }
                EXPECT_NEAR(sample(1, p010 ? 2 * block : block, 0), std::round(512 + 896 * cb / 4), 1);
                EXPECT_NEAR(
                    sample(p010 ? 1 : 2, p010 ? 2 * block + 1 : block, 0), std::round(512 + 896 * cr / 4), 1
                );
            }
            if (reference.empty()) {
                reference = codes;
            } else {
                EXPECT_EQ(codes, reference);
            }
        }
    }
}

TEST(HdrTest, TenBitPqRampThroughUnpackWorkingSpaceAndBothSinks) {
    // Set the target peak to the signal ceiling to exercise the transfer
    // round trip without intentional highlight compression.
    constexpr int w = 878, h = 32;
    CompositionPlan plan;
    plan.colorSettings = newProjectColorSettings();
    plan.colorSettings.video.mode = ProjectMode::Hdr;
    plan.colorSettings.video.peakNits = 10000;
    plan.settings = TimelineSettings::fromTimelineSettings(w, h, 24);
    auto choice = color::videoOutput(plan.colorSettings, false);
    choice.video.dither = false;
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    PlaceboConverter converter;
    RenderRequest request;
    request.plan = &plan;
    request.settings = plan.settings;
    request.sourceMode = true;
    request.sourceId = "ramp";
    // Reuse the same libplacebo renderer after an alpha-bearing RGB still.
    request.source = graphics::loadImage(HDR_PNG);
    ASSERT_TRUE(engine.renderOutput(request, choice, &error)) << error;
    std::vector<int> reference;
    for (bool interleaved : {false, true}) {
        auto input = VideoEncoder::reserveInput(w, h, interleaved, VideoStandard::Pq);
        for (int p = 0; p < (interleaved ? 2 : 3); ++p) {
            for (int y = 0; y < (p ? h / 2 : h); ++y) {
                auto* line = reinterpret_cast<uint16_t*>(input->data[p] + y * input->linesize[p]);
                for (int x = 0; x < (p && !interleaved ? w / 2 : w); ++x) {
                    line[x] = uint16_t((p ? 512 : 64 + std::min(876, x)) << (interleaved ? 6 : 0));
                }
            }
        }
        request.source = VideoFrame::decoded(input, {}, 0, 1);
        auto output = engine.renderOutput(request, choice, &error);
        ASSERT_TRUE(output) << error;
        auto linear = engine.download(output, DownloadFormat::RgbaFloat, &error);
        ASSERT_TRUE(linear) << error;
        auto* norm = reinterpret_cast<float*>(linear->data[0]);
        auto predicted = [&](int x) {
            const auto y = std::pow(norm[4 * x] * 203. / 10000., 2610. / 16384);
            return 64 + 876 * std::pow((3424. / 4096 + 2413. / 128 * y) / (1 + 2392. / 128 * y), 2523. / 32);
        };
        double worst = 0;
        for (int x = 0; x <= 876; ++x) {
            worst = std::max(worst, std::abs(predicted(x) - x - 64));
        }
        EXPECT_LE(worst, 0.5);
        std::cout << "Inverse PQ before encoder peak error " << worst << ", white " << predicted(876) << '\n';
        for (bool p010 : {false, true}) {
            auto dest = VideoEncoder::reserveInput(w, h, p010, VideoStandard::Pq);
            converter.download(output, *dest);
            int maxError = 0, padding = 0, merged = 0;
            std::vector<int> samples;
            for (int p = 0; p < (p010 ? 2 : 3); ++p) {
                for (int y = 0; y < (p ? h / 2 : h); ++y) {
                    auto* line = reinterpret_cast<const uint16_t*>(dest->data[p] + y * dest->linesize[p]);
                    for (int x = 0; x < (p && !p010 ? w / 2 : w); ++x) {
                        const int value = line[x] >> (p010 ? 6 : 0);
                        padding += p010 && (line[x] & 63);
                        maxError = std::max(maxError, std::abs(value - (p ? 512 : 64 + std::min(876, x))));
                        if (!p && x && x <= 876 && line[x] <= line[x - 1]) {
                            ++merged;
                        }
                        if (!p && !y) {
                            samples.push_back(value);
                        }
                    }
                }
            }
            std::cout << "PQ ramp " << (interleaved ? "P010" : "planar") << " to "
                      << (p010 ? "P010" : "planar") << " max error " << maxError << ", non-increasing steps "
                      << merged << ", padding errors " << padding << ", endpoints " << samples.front() << "/"
                      << samples.back() << '\n';
            EXPECT_EQ(samples.front(), 64);
            EXPECT_EQ(samples.back(), 940);
            EXPECT_LE(maxError, 1);
            EXPECT_EQ(merged, 0);
            EXPECT_EQ(padding, 0);
            if (reference.empty()) {
                reference = samples;
            } else {
                EXPECT_EQ(reference, samples);
            }
        }
    }
}

ExportRequest stairs(const fs::path& root) {
    VideoProject project;
    ProjectFile file;
    Timeline timeline;
    timeline.id = "hdr";
    timeline.width = 320;
    timeline.height = 192;
    timeline.fps = 24;
    Track track;
    track.id = "video";
    track.muted = true;
    Clip clip;
    clip.id = "strip";
    clip.mediaRef = "stairs";
    clip.durationFrames = 6;
    track.clips.push_back(clip);
    timeline.tracks.push_back(track);
    file.timelines.push_back(timeline);
    file.activeTimelineId = timeline.id;
    file.colorSettings.video.mode = ProjectMode::Hdr;
    MediaManifest manifest;
    MediaManifestEntry entry;
    entry.id = "stairs";
    entry.name = "stairs";
    entry.duration = 0.25;
    entry.source = {MediaSource::Kind::External, HDR_FIXTURE};
    EXPECT_TRUE(manifest.add(entry));
    std::string error;
    EXPECT_TRUE(project.editor().replaceDocument(file, manifest, {}, &error)) << error;
    ExportRequest request;
    request.snapshot = project.snapshot();
    auto& config = request.configuration.emplace();
    for (auto standard : {VideoStandard::Pq, VideoStandard::Hlg, VideoStandard::Hdr10, VideoStandard::Sdr}) {
        auto& target = config.targets.emplace_back();
        target.outputPath = (root / (std::to_string(int(standard)) + ".mp4")).string();
        target.videoCodec = ExportVideoCodec::H265;
        target.delivery.standard = standard;
        target.bitDepth = target.delivery.hdr() ? 10 : 8;
        target.audio.clear();
        target.crf = 12;
        target.preset = "ultrafast";
        target.threads = 2;
        if (standard == VideoStandard::Hdr10) {
            auto& m = target.delivery.mastering.emplace();
            m.chromaticities = std::array{0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290};
            m.minNits = 0.005;
            m.maxNits = 1000;
            m.maxCll = 1000;
            m.maxFall = 400;
            target.delivery.verified = true;
        }
    }
    return request;
}

struct Folder {
    fs::path path = fs::temp_directory_path() / ("berg-hdr-" + makeUuid());

    Folder() {
        fs::create_directories(path);
    }

    ~Folder() {
        if (std::getenv("BERG_KEEP_HDR_SAMPLES")) {
            std::cout << path.string() << std::endl;
        } else {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};

TEST(HdrTest, HardwareCandidatesRespectP010AndActiveRenderDevice) {
    for (auto standard : {VideoStandard::Pq, VideoStandard::Hlg}) {
        for (auto backend : {EncoderBackend::NVENC, EncoderBackend::AMF}) {
            const auto* name = backend == EncoderBackend::AMF ? "hevc_amf" : "hevc_nvenc";
            ResolvedExportTarget resolved{{}, ExportTimeline(6, {24, 1}, {})};
            auto& target = resolved.settings;
            target.videoCodec = ExportVideoCodec::H265;
            target.bitDepth = 10;
            target.delivery.standard = standard;
            target.backend = backend;
            target.bitRate = 3000000;
            for (auto device : {42u, 43u}) {
                for (bool p010 : {false, true}) {
                    encoding_detail::EncoderInventory inventory{
                        42, {{name, {device}, p010}}, {"libx265", {}, true}
                    };
                    for (bool fallback : {false, true}) {
                        target.allowSoftwareFallback = fallback;
                        PreflightReport report;
                        encoding_detail::selectEncoders(resolved, report, inventory);
                        const bool native = p010 && device == 42;
                        EXPECT_EQ(report.ok(), native || fallback);
                        ASSERT_EQ(resolved.candidates.size(), size_t(native) + size_t(fallback));
                        if (native) {
                            EXPECT_EQ(resolved.candidates.front().name, name);
                        }
                        if (fallback) {
                            EXPECT_EQ(resolved.candidates.back().name, "libx265");
                        }
                        EXPECT_EQ(target.bitDepth, 10);
                        EXPECT_EQ(target.delivery.standard, standard);
                    }
                }
            }
        }
    }
}

TEST(HdrTest, RejectsDowngradeAndUnverifiedMetadata) {
    Folder folder;
    auto request = stairs(folder.path);
    auto& targets = request.configuration->targets;
    targets[2].delivery.verified = false;
    EXPECT_FALSE(ExportEngine::preflight(request).ok());
    targets[2].delivery.verified = true;
    targets[2].delivery.mastering->chromaticities = std::array{.3, .3, .3, .3, .3, .3, .3, .3};
    EXPECT_FALSE(ExportEngine::preflight(request).ok());
    targets.resize(1);
    auto& t = targets.front();
    t.backend = EncoderBackend::QSV;
    EXPECT_FALSE(ExportEngine::preflight(request).ok());
    t.allowSoftwareFallback = true;
    auto report = ExportEngine::preflight(request);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.resolved.targets.front().candidates.front().name, "libx265");
    t.bitDepth = 8;
    EXPECT_FALSE(ExportEngine::preflight(request).ok());
    t.bitDepth = 10;
    t.delivery.standard = VideoStandard::Vivid;
    EXPECT_FALSE(ExportEngine::preflight(request).ok());
}

void verifyOutput(const ExportTarget& target) {
    AVFormatContext* raw = nullptr;
    ASSERT_GE(avformat_open_input(&raw, target.outputPath.c_str(), nullptr, nullptr), 0);
    std::shared_ptr<AVFormatContext> input(raw, [](AVFormatContext* f) { avformat_close_input(&f); });
    ASSERT_GE(avformat_find_stream_info(raw, nullptr), 0);
    const auto& p = *raw->streams[0]->codecpar;
    bool hdr = target.delivery.hdr();
    EXPECT_EQ(p.format, hdr ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P);
    if (hdr) {
        EXPECT_EQ(p.profile, AV_PROFILE_HEVC_MAIN_10);
    }
    EXPECT_EQ(p.color_primaries, hdr ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709);
    EXPECT_EQ(p.color_trc, videoTransfer(target.delivery.standard));
    EXPECT_EQ(p.color_space, hdr ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709);
    EXPECT_EQ(p.color_range, AVCOL_RANGE_MPEG);
    auto metadata = streamColor(p);
    EXPECT_EQ(metadata.mastering, target.delivery.mastering.value_or(MasteringDisplay{}));
    const auto codec = avcodec_find_decoder(p.codec_id);
    std::shared_ptr<AVCodecContext> ctx(avcodec_alloc_context3(codec), [](AVCodecContext* c) {
        avcodec_free_context(&c);
    });
    ASSERT_GE(avcodec_parameters_to_context(ctx.get(), &p), 0);
    ASSERT_GE(avcodec_open2(ctx.get(), codec, nullptr), 0);
    std::shared_ptr<AVPacket> packet(av_packet_alloc(), [](AVPacket* p) { av_packet_free(&p); });
    std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    int frames = 0;
    for (;;) {
        const bool end = av_read_frame(raw, packet.get()) < 0;
        ASSERT_GE(avcodec_send_packet(ctx.get(), end ? nullptr : packet.get()), 0);
        av_packet_unref(packet.get());
        while (avcodec_receive_frame(ctx.get(), frame.get()) == 0) {
            ++frames;
            EXPECT_EQ(frame->color_trc, p.color_trc);
            EXPECT_EQ(frame->color_primaries, p.color_primaries);
            EXPECT_EQ(frame->colorspace, p.color_space);
            EXPECT_EQ(frame->format, p.format);
            EXPECT_EQ(frame->color_range, p.color_range);
            auto color = resolveFrameColor(*frame, {}, 0, 1);
            EXPECT_TRUE(color.dynamic.empty());
            EXPECT_EQ(color.mastering, target.delivery.mastering.value_or(MasteringDisplay{}));
            auto y = [&](int i) {
                auto row = frame->data[0] + 80 * frame->linesize[0];
                return hdr ? int(reinterpret_cast<uint16_t*>(row)[20 + i * 40]) : int(row[20 + i * 40]);
            };
            for (int i = 1; i < 8; ++i) {
                EXPECT_GT(y(i), y(i - 1));
            }
            if (hdr) {
                EXPECT_GT(y(7), 600); // PQ 100 nit would be around code 509.
            }
        }
        if (end) {
            break;
        }
    }
    EXPECT_EQ(frames, 6);
}

TEST(HdrTest, SimpleExportUsesFrozenPqOrHlgWhileExplicitTargetsRemainIndependent) {
    Folder folder;
    auto task = stairs(folder.path);
    VideoProject project;
    std::string error;
    ASSERT_TRUE(
        project.editor().replaceDocument(task.snapshot.project(), task.snapshot.manifest(), {}, &error)
    ) << error;
    for (auto standard : {HdrStandard::Pq, HdrStandard::Hlg}) {
        auto settings = project.editor().project().colorSettings;
        settings.video.standard = standard;
        project.editor().setColorSettings(settings);
        ExportRequest simple;
        simple.outputPath = (folder.path / "default.mp4").string();
        simple.snapshot = project.snapshot();
        const auto frozen = freezeExport(simple);
        ASSERT_TRUE(frozen.preparationError.empty()) << frozen.preparationError;
        ASSERT_EQ(frozen.output.targets.size(), 1);
        auto& target = frozen.output.targets.front();
        EXPECT_EQ(target.videoCodec, ExportVideoCodec::H265);
        EXPECT_EQ(target.bitDepth, 10);
        EXPECT_EQ(
            target.delivery.standard, standard == HdrStandard::Pq ? VideoStandard::Pq : VideoStandard::Hlg
        );
        EXPECT_TRUE(ExportEngine::preflight(simple).errors.empty());
        simple.videoCodec = ExportVideoCodec::H264;
        EXPECT_FALSE(ExportEngine::preflight(simple).errors.empty());
        simple.configuration.emplace().targets.push_back(task.configuration->targets.back());
        auto sdr = freezeExport(simple);
        EXPECT_EQ(sdr.output.targets.front().delivery.standard, VideoStandard::Sdr);
        EXPECT_EQ(sdr.output.targets.front().bitDepth, 8);
    }
}

TEST(HdrTest, MultiTargetMain10) {
    Folder folder;
    auto request = stairs(folder.path);
    ExportEngine engine;
    std::string error;
    ASSERT_TRUE(engine.start(request, &error)) << error;
    engine.wait();
    ASSERT_TRUE(engine.result().succeeded()) << engine.result().stage << " " << engine.result().error;
    for (const auto& target : request.configuration->targets) {
        verifyOutput(target);
    }
}

RenderRequest picture(const CompositionVideoSample& sample) {
    RenderRequest request;
    request.plan = sample.plan.get();
    request.immutablePlan = sample.plan;
    request.layers = sample.layers;
    request.settings = sample.settings;
    request.targetFrame = sample.targetPosition;
    request.strict = true;
    request.requireResolvedInput = true;
    request.blank = sample.blank;
    return request;
}

void checkMarker(const FrameColor& source, int index, int base, uint64_t generation) {
    EXPECT_EQ(source.generation, generation);
    EXPECT_EQ(source.stream, 0);
    EXPECT_GT(source.identity, 0);
    EXPECT_GT(source.sourceVersion, 0);
    ASSERT_EQ(source.dynamic.size(), index == 2 ? 0u : 1u) << index;
    if (index == 2) {
        return;
    }
    const auto& data = source.dynamic.front();
    ASSERT_EQ(data.format, DynamicFormat::Hdr10Plus);
    AVDynamicHDRPlus marker{};
    ASSERT_GE(data.data.size(), sizeof(marker));
    std::memcpy(&marker, data.data.data(), sizeof(marker));
    EXPECT_EQ(marker.num_windows, 1);
    EXPECT_DOUBLE_EQ(av_q2d(marker.targeted_system_display_maximum_luminance), base + index);
}

TEST(HdrTest, VividHevcMissingMetadataAndHlgBaseSurviveBFramesAndSeek) {
    Folder folder;
    const auto path = (folder.path / "Vivid-HLG.mp4").string();
    ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(path, 3000, HLG_FIXTURE, true));
    color::ColorConfiguration config;
    auto colors = newProjectColorSettings();
    for (bool hardware : {false, true}) {
        media_source::SourceConfig input;
        input.path = path;
        input.version = 17;
        input.hardware = hardware;
        input.allowFallback = false;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        auto decoder = media_source::createMediaSource();
        auto opened = decoder->open(input);
        if (hardware && !opened) {
            GTEST_SKIP() << "D3D11VA unavailable";
        }
        ASSERT_TRUE(opened) << opened.error;
        uint64_t generation = 0;
        for (int i : {0, 1, 2, 3, 4, 5, 1, 2, 4, 0, 2}) {
            SCOPED_TRACE(testing::Message() << "hardware=" << hardware << " frame=" << i);
            auto sample = decoder->videoFrame({i, {1, 24}}, {++generation});
            ASSERT_TRUE(sample) << sample.error;
            const auto& frame = *sample.value.frame;
            const auto* meta = frame.sourceColor();
            ASSERT_TRUE(meta);
            EXPECT_EQ(meta->generation, generation);
            ASSERT_EQ(meta->dynamic.size(), i == 2 ? 0 : 1);
            auto layer = color::resolveLayer(config, frame, &colors, "test", ClipType::Video);
            EXPECT_EQ(layer.selection.colorSpace, "Rec.2100-HLG - Display");
            EXPECT_EQ(
                std::ranges::count_if(
                    layer.selection.warnings,
                    [](const auto& issue) { return issue.reason == color::InputIssue::BaseLayerOnly; }
                ),
                i == 2 ? 0 : 1
            );
            if (i == 2) {
                continue;
            }
            const auto& data = meta->dynamic.front();
            EXPECT_EQ(data.format, DynamicFormat::Vivid);
            AVDynamicHDRVivid marker{};
            ASSERT_GE(data.data.size(), sizeof(marker));
            std::memcpy(&marker, data.data.data(), sizeof(marker));
            EXPECT_EQ(marker.num_windows, 1);
            EXPECT_EQ(marker.params[0].maximum_maxrgb.num, 3000 + i);
        }
    }
}

TEST(HdrTest, ReorderedHevcUsesPictureTimestampsAndDropsAbsentSei) {
    Folder folder;
    auto path = (folder.path / "Bframes.mp4").string();
    ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(path, 3200, HDR_FIXTURE));
    for (bool hardware : {false, true}) {
        media_source::SourceConfig input;
        input.path = path;
        input.version = 17;
        input.historyFrames = 2;
        input.hardware = hardware;
        input.allowFallback = false;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        auto decoder = media_source::createMediaSource();
        auto opened = decoder->open(input);
        if (hardware && !opened) {
            GTEST_SKIP() << "D3D11VA unavailable";
        }
        ASSERT_TRUE(opened) << opened.error;
        uint64_t generation = 0;
        for (int i : {0, 1, 2, 3, 4, 5, 1, 4, 2, 0, 2, 3, 5, 4, 3, 2, 1, 0}) {
            SCOPED_TRACE(testing::Message() << "hardware=" << hardware << " i=" << i);
            auto sample = decoder->videoFrame({i, {1, 24}}, {++generation});
            ASSERT_TRUE(sample) << sample.error;
            ASSERT_NE(sample.value.frame->sourceColor(), nullptr);
            checkMarker(*sample.value.frame->sourceColor(), i, 3200, generation);
            EXPECT_NEAR(sample.value.begin.seconds(), i / 24., 1.e-6);
        }
    }
}

TEST(HdrTest, FractionalCutsRetainSourceTimeMarkersAndInterpolationInBothDirections) {
    Folder folder;
    const auto path = (folder.path / "cut.mp4").string();
    ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(path, 1800));
    for (bool reverse : {false, true}) {
        VideoProject project;
        auto& editor = project.editor();
        editor.setProfile(TimelineSettings::fromTimelineSettings(320, 192, 24));
        std::string error;
        ASSERT_TRUE(editor.importMedia(path, &error)) << error;
        auto result = editor.placeClip(editor.manifest().entries().front().id, 0, 6);
        ASSERT_TRUE(result.changed()) << result.message;
        const auto id = result.affectedIds.back();
        ASSERT_TRUE(editor.setPlayback(id, 1.25, reverse, true).changed());
        EXPECT_EQ(editor.activeTimeline()->clipById(id)->durationFrames, 4);
        ASSERT_TRUE(editor.setPlayback(id, .5, reverse, true).changed());
        EXPECT_EQ(editor.activeTimeline()->clipById(id)->durationFrames, 12);
        auto check = [&](int start, int end) {
            auto saved = ProjectCodec::encode(editor.project());
            ProjectFile reopened;
            ASSERT_TRUE(ProjectCodec::decode(saved, reopened, &error)) << error;
            ASSERT_EQ(reopened.timelines, editor.project().timelines);
            CompositionPlan plan;
            ASSERT_TRUE(CompositionBuilder::build(project.snapshot(), plan, &error)) << error;
            CompositionExecutor executor;
            ASSERT_TRUE(executor.open(plan, {}));
            for (int i = start; i < end; ++i) {
                SCOPED_TRACE(testing::Message() << "i=" << i << " reverse=" << reverse);
                auto generation = uint64_t(i + 100);
                auto sample = executor.videoFrame(i, {generation});
                ASSERT_TRUE(sample) << sample.error;
                ASSERT_EQ(sample.value.layers.size(), 1);
                const auto& layer = sample.value.layers.front();
                const auto relative = reverse ? 11 - i : i;
                const int index = relative / 2;
                const bool interpolate = relative % 2 && index < 5;
                EXPECT_NEAR(plan.videoSamplesAt(i).front().sourceSeconds, relative / 48., 1.e-8);
                ASSERT_NO_FATAL_FAILURE(checkMarker(*layer.frame->sourceColor(), index, 1800, generation));
                EXPECT_NEAR(layer.nextWeight, interpolate ? .5 : 0., 1.e-6);
                ASSERT_EQ(bool(layer.nextFrame), interpolate);
                if (interpolate) {
                    ASSERT_NO_FATAL_FAILURE(
                        checkMarker(*layer.nextFrame->sourceColor(), index + 1, 1800, generation)
                    );
                }
            }
        };
        ASSERT_TRUE(editor.trimClip(id, TrimEdge::Left, 1).changed());
        ASSERT_NO_FATAL_FAILURE(check(1, 12));
        ASSERT_TRUE(editor.trimClip(id, TrimEdge::Left, -1).changed());
        ASSERT_NO_FATAL_FAILURE(check(0, 12));
        ASSERT_TRUE(editor.splitClip(id, 5).changed());
        ASSERT_NO_FATAL_FAILURE(check(0, 12));
    }
}

TEST(HdrTest, PerFrameHdr10PlusThroughSeekReverseRetimeInterpolationAndDelivery) {
    Folder folder;
    VideoProject project;
    auto& editor = project.editor();
    editor.setProfile(TimelineSettings::fromTimelineSettings(320, 192, 24));
    std::string error;
    std::array<std::string, 2> clips;
    for (int i = 0; i < 2; ++i) {
        const auto path = (folder.path / ("source" + std::to_string(i) + ".mp4")).string();
        ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(path, i ? 2000 : 1000));
        ASSERT_TRUE(editor.importMedia(path, &error)) << error;
        auto result = editor.placeClip(editor.manifest().entries().back().id, 0, 6, 0, {}, true);
        ASSERT_TRUE(result.changed()) << result.message;
        clips[i] = result.affectedIds.back();
        ASSERT_TRUE(editor.setPlayback(clips[i], 0.5, i != 0, true).changed());
    }
    ASSERT_TRUE(editor.setClipOpacity(clips[1], 0.25).changed());
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    // Grade the reverse track by a stop after decoding and interpolating the
    // two independently tagged inputs. The result must retain superwhites.
    auto grade = JsonValue::parse(
        R"([{"type":"video.colorGrade","schemaVersion":1,"params":{"exposure":{"value":1.0}}}])"
    );
    ASSERT_TRUE(editor.setClipEffects(clips[1], grade).changed());
    auto saved = ProjectCodec::encode(editor.project());
    ProjectFile reopened;
    ASSERT_TRUE(ProjectCodec::decode(saved, reopened, &error)) << error;
    EXPECT_EQ(reopened.timelines, editor.project().timelines);
    CompositionPlan plan;
    ASSERT_TRUE(CompositionBuilder::build(project.snapshot(), plan, &error)) << error;
    ASSERT_EQ(plan.frameCount, 12);
    CompositionExecutor executor;
    CompositionExecutor::Options options;
    options.historyFrames = 6;
    options.parallel = true;
    ASSERT_TRUE(executor.open(plan, options));
    RenderEngine engine;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    color::ColorConfiguration config;
    auto toWorking = config.processor("Rec.2100-PQ - Display", color::kWorkingSpace);
    auto luma = [&](int frame) {
        const float pq = (320 + frame * 64) / 876.f;
        float rgba[]{pq, pq, pq, 1};
        toWorking.applyRGBA(rgba, 1);
        return rgba[0];
    };
    uint64_t generation = 0;
    std::shared_ptr<const FrameColor> retained;
    for (int frame : {0, 9, 4, 5, 6, 5, 4, 3, 2, 1, 0, 0, 7, 8, 10, 11}) {
        auto sample = executor.videoFrame(frame, {++generation});
        ASSERT_TRUE(sample) << sample.error;
        if (retained) {
            EXPECT_EQ(retained->generation, generation - 1);
        }
        ASSERT_EQ(sample.value.layers.size(), 2u);
        auto output = engine.render(picture(sample.value), &error);
        ASSERT_TRUE(output) << error;
        EXPECT_EQ(output.position(), frame);
        size_t traces = 0;
        double expected = 0;
        for (const auto& layer : sample.value.layers) {
            const bool reverse = layer.clipId == clips[1];
            const int local = reverse ? 11 - frame : frame;
            const auto index = local / 2;
            const auto blend = (local % 2 && index < 5);
            const int base = reverse ? 2000 : 1000;
            const auto check = [&](const VideoFrame& picture, int n) {
                ASSERT_NE(picture.sourceColor(), nullptr);
                const auto& metadata = *picture.sourceColor();
                ASSERT_NO_FATAL_FAILURE(checkMarker(metadata, n, base, generation));
                EXPECT_EQ(metadata.sourcePts, picture.pts());
                EXPECT_NEAR(metadata.sourcePts * picture.timeBase().toDouble(), n / 24., 0.00001);
                const auto& items = output.colorPlan().inputs;
                EXPECT_TRUE(std::ranges::any_of(items, [&](const auto& item) {
                    const bool graded = std::ranges::any_of(item.steps, [](const auto& step) {
                        return step.transform == color::Transform::Grade;
                    });
                    return item.clip == layer.clipId && graded == reverse && item.original &&
                           item.original->identity == metadata.identity &&
                           item.original->generation == generation;
                }));
                ++traces;
            };
            ASSERT_NO_FATAL_FAILURE(check(*layer.frame, index));
            EXPECT_EQ(bool(layer.nextFrame), blend);
            EXPECT_NEAR(layer.nextWeight, blend ? 0.5 : 0, 0.00001);
            if (blend) {
                ASSERT_NE(layer.nextFrame, nullptr);
                ASSERT_NO_FATAL_FAILURE(check(*layer.nextFrame, index + 1));
            }
            expected +=
                (reverse ? 0.25 * 2 : 0.75) * (blend ? (luma(index) + luma(index + 1)) * .5 : luma(index));
        }
        EXPECT_EQ(output.colorPlan().inputs.size(), traces);
        retained = output.colorPlan().inputs.front().original;
        auto pixels = engine.download(output, DownloadFormat::RgbaFloat, &error);
        ASSERT_TRUE(pixels) << error;
        auto r = reinterpret_cast<float*>(pixels->data[0] + 80 * pixels->linesize[0])[120 * 4];
        EXPECT_NEAR(r, expected, expected * .01);
    }
    auto request = stairs(folder.path);
    request.snapshot = project.snapshot();
    auto& targets = request.configuration->targets;
    targets.erase(targets.begin() + 1, targets.begin() + 3);
    ExportEngine exporter;
    ASSERT_TRUE(exporter.start(request, &error)) << error;
    exporter.wait();
    const auto result = exporter.result();
    ASSERT_TRUE(result.succeeded()) << result.error;
    EXPECT_EQ(
        std::ranges::count_if(
            result.warnings,
            [](const auto& message) {
                return message.find("Dynamic HDR mapping hints ignored") != std::string::npos;
            }
        ),
        2
    );
    for (const auto& target : targets) {
        auto input = media_source::createMediaSource();
        media_source::SourceConfig source;
        source.path = target.outputPath;
        source.audio = {48000, 2, ChannelLayout::Stereo};
        ASSERT_TRUE(input->open(source));
        for (int i = 0; i < 12; ++i) {
            auto frame = input->videoFrame({i, {1, 24}}, {1});
            ASSERT_TRUE(frame) << frame.error;
            const auto* m = frame.value.frame->sourceColor();
            ASSERT_TRUE(m);
            EXPECT_TRUE(m->dynamic.empty());
            EXPECT_FALSE(m->defaults.hdr10Plus);
            EXPECT_FALSE(m->defaults.dolbyVision);
            EXPECT_EQ(m->mastering, MasteringDisplay{});
        }
    }
}

TEST(HdrTest, NativeStillAndSceneLinearExr) {
    auto png = graphics::loadImage(HDR_PNG);
    ASSERT_EQ(png->spec().format, AV_PIX_FMT_RGBA);
    EXPECT_EQ(png->spec().colorTransfer, AVCOL_TRC_IEC61966_2_1);
    EXPECT_EQ(png->get()->data[0][0], 255);
    EXPECT_NEAR(png->get()->data[0][3], 127.5, 1);
    auto exr = graphics::loadImage(HDR_EXR);
    ASSERT_EQ(exr->spec().format, AV_PIX_FMT_RGBAF32);
    auto* pixel = reinterpret_cast<float*>(exr->get()->data[0]);
    EXPECT_FLOAT_EQ(pixel[0], 1.5);
    EXPECT_FLOAT_EQ(pixel[1], 0.5);
    EXPECT_FLOAT_EQ(pixel[2], -0.25);
    EXPECT_EQ(exr->spec().colorTransfer, AVCOL_TRC_LINEAR);
    CompositionExecutor source;
    auto opened = source.openSource(HDR_PNG, {});
    ASSERT_TRUE(opened) << opened.error;
    EXPECT_TRUE(opened.value.sourceMode);
    EXPECT_FALSE(opened.value.hasAudio);
    auto first = source.videoFrame(0, {1});
    auto last = source.videoFrame(opened.value.frameCount - 1, {2});
    ASSERT_TRUE(first && last);
    ASSERT_TRUE(first.value.source && last.value.source);
    EXPECT_EQ(first.value.source->sourceColor()->identity, last.value.source->sourceColor()->identity);
    EXPECT_EQ(first.value.source->sourceColor()->generation, 1);
    EXPECT_EQ(last.value.source->sourceColor()->generation, 2);
}

TEST(HdrTest, ExrSceneExposureUsesFrozenProjectAndPreservesSignedLinearPixels) {
    VideoProject project;
    auto& editor = project.editor();
    editor.setProfile(TimelineSettings::fromTimelineSettings(320, 192, 24));
    std::string error;
    ASSERT_TRUE(editor.importMedia(HDR_EXR, &error)) << error;
    const auto id = editor.manifest().entries().front().id;
    ASSERT_TRUE(editor.placeClip(id, 0, 6).changed());
    auto settings = newProjectColorSettings();
    settings.inputColorSpaces[id] = "ACEScg";
    settings.video.mode = ProjectMode::Hdr;
    settings.video.referenceWhite = 250;
    auto& input = settings.video.inputs[id];
    input.reference = InputReference::Scene;
    input.exposureStops = 1;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    const auto original = project.snapshot();
    RenderEngine engine;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    auto draw = [&](const auto& snapshot, double gain) {
        CompositionPlan plan;
        ASSERT_TRUE(CompositionBuilder::build(snapshot, plan, &error)) << error;
        CompositionExecutor executor;
        ASSERT_TRUE(executor.open(plan, {}));
        auto packet = executor.videoFrame(0, {11});
        ASSERT_TRUE(packet) << packet.error;
        const auto frame = engine.render(picture(packet.value), &error);
        ASSERT_TRUE(frame) << error;
        const auto& sources = frame.colorPlan().inputs;
        ASSERT_EQ(sources.size(), 1);
        EXPECT_DOUBLE_EQ(sources[0].gain, gain);
        auto rgba = engine.download(frame, DownloadFormat::RgbaFloat, &error);
        ASSERT_TRUE(rgba) << error;
        const auto* pixel = reinterpret_cast<float*>(rgba->data[0] + 96 * rgba->linesize[0]) + 160 * 4;
        EXPECT_NEAR(pixel[0], 1.5 * gain, 0.002 * gain);
        EXPECT_NEAR(pixel[1], 0.5 * gain, 0.002 * gain);
        EXPECT_NEAR(pixel[2], -0.25 * gain, 0.002 * gain);
        EXPECT_FLOAT_EQ(pixel[3], 1);
    };
    draw(original, 5.0);
    input.exposureStops = -1;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    draw(project.snapshot(), 1.25);
    draw(original, 5.0);
    settings.video.referenceWhite = 203;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    draw(project.snapshot(), 1.015);
    ASSERT_TRUE(editor.undo());
    draw(project.snapshot(), 1.25);
    ASSERT_TRUE(editor.undo());
    draw(project.snapshot(), 5.0);
}

TEST(HdrTest, TitlePngAndLocalPqOverSdrSurviveProjectReloadAndExport) {
    Folder folder;
    VideoProject project;
    auto& editor = project.editor();
    editor.setProfile(TimelineSettings::fromTimelineSettings(320, 192, 24));
    std::string error;
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    settings.video.standard = HdrStandard::Hlg;
    settings.video.peakNits = 1500;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    auto place = [&](const char* path) {
        if (!editor.importMedia(path, &error)) {
            throw std::runtime_error(error);
        }
        auto id = editor.manifest().entries().back().id;
        auto result = editor.placeClip(id, 0, 6, 0, {}, true);
        if (!result.changed()) {
            throw std::runtime_error(result.message);
        }
        return result.affectedIds.back();
    };
    place(HEISENBERG_TEST_SDR_GRAY);
    const auto pip = place(HDR_FIXTURE);
    ClipAppearancePatch position;
    position.width = position.height = 0.35;
    position.centerX = position.centerY = 0.25;
    ASSERT_TRUE(editor.setClipAppearance(pip, position).changed());
    const auto sticker = place(HDR_PNG);
    position.centerX = 0.75;
    ASSERT_TRUE(editor.setClipAppearance(sticker, position).changed());
    ASSERT_EQ(editor.activeTimeline()->clipById(sticker)->mediaType, ClipType::Image);
    auto result = editor.addTextClip("HDR", true, 0, 6, JsonValue{{"fontSize", 30}});
    ASSERT_TRUE(result.changed()) << result.message;
    const auto caption = result.affectedIds.back();
    ASSERT_TRUE(editor.editTextClip(caption, "WHITE", JsonValue{{"fontSize", 32}}).changed());
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(editor.activeTimeline()->clipById(caption)->textContent, "HDR");
    const auto package = (folder.path / "graphics.berg").string();
    ASSERT_TRUE(project.saveAs(package, &error)) << error;
    VideoProject restored;
    ASSERT_TRUE(restored.loadPackage(package, &error)) << error;
    EXPECT_EQ(restored.editor().project().colorSettings, settings);
    EXPECT_EQ(
        *restored.editor().activeTimeline()->clipById(caption), *editor.activeTimeline()->clipById(caption)
    );
    RenderEngine engine;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    auto draw = [&](bool visible, bool showSticker = true) {
        CompositionPlan plan;
        if (!CompositionBuilder::build(restored.snapshot(), plan, &error)) {
            throw std::runtime_error(error);
        }
        for (auto& track : plan.tracks) {
            if (!track.clips.empty() && track.clips.front().id == pip) {
                track.hidden = !visible;
            } else if (!track.clips.empty() && track.clips.front().id == sticker) {
                track.hidden = !showSticker;
            }
        }
        CompositionExecutor executor;
        auto opened = executor.open(plan, {});
        if (!opened) {
            throw std::runtime_error(opened.error);
        }
        auto frame = executor.videoFrame(1, {7});
        if (!frame) {
            throw std::runtime_error(frame.error);
        }
        auto rendered =
            engine.renderOutput(picture(frame.value), color::videoOutput(settings, false), &error);
        if (!rendered) {
            throw std::runtime_error(error);
        }
        EXPECT_EQ(rendered.colorPlan().inputs.size(), 2u + visible + showSticker);
        for (const auto& trace : rendered.colorPlan().inputs) {
            if (trace.clip == caption || trace.clip == sticker) {
                EXPECT_DOUBLE_EQ(trace.gain, 2.03);
            }
        }
        return engine.download(rendered, DownloadFormat::RgbaFloat, &error);
    };
    auto bg = draw(false), fg = draw(true), plain = draw(false, false);
    ASSERT_TRUE(bg && fg && plain) << error;
    // Uniform half-transparent white in the centre of the PNG. Alpha is coverage,
    // not a component of either the transfer function or the reference white gain.
    auto* clean = reinterpret_cast<float*>(plain->data[0] + 48 * plain->linesize[0]) + 240 * 4;
    auto* over = reinterpret_cast<float*>(fg->data[0] + 48 * fg->linesize[0]) + 240 * 4;
    const float coverage = graphics::loadImage(HDR_PNG)->get()->data[0][3] / 255.f;
    for (int c = 0; c < 3; ++c) {
        EXPECT_NEAR(over[c], std::lerp(clean[c], 1.f, coverage), 0.003);
    }
    EXPECT_FLOAT_EQ(over[3], 1);
    EXPECT_GT(over[0] - clean[0], 0.2);

    ASSERT_EQ(fg->width, 320);
    ASSERT_EQ(fg->height, 192);
    int white = 0, changed = 0;
    double outside = 0;
    for (int y = 0; y < 192; ++y) {
        auto* a = reinterpret_cast<float*>(bg->data[0] + y * bg->linesize[0]);
        auto* b = reinterpret_cast<float*>(fg->data[0] + y * fg->linesize[0]);
        for (int x = 0; x < 320; ++x) {
            for (int c = 0; c < 3; ++c) {
                const double delta = std::abs(a[x * 4 + c] - b[x * 4 + c]);
                if (x > 148 || y > 100) {
                    outside = std::max(outside, delta);
                } else if (delta > 0.01) {
                    ++changed;
                }
            }
            if (y > 120 && std::abs(b[4 * x] - 1.f) < 0.01 && std::abs(b[4 * x + 1] - 1.f) < 0.01) {
                ++white;
            }
        }
    }
    std::cout << "PiP outside max change " << outside << ", caption white pixels " << white << '\n';
    EXPECT_EQ(outside, 0);
    EXPECT_GT(changed, 1000);
    EXPECT_GT(white, 20);
    auto request = stairs(folder.path);
    request.snapshot = restored.snapshot();
    request.configuration->targets.resize(1);
    ExportEngine exporter;
    ASSERT_TRUE(exporter.start(request, &error)) << error;
    exporter.wait();
    ASSERT_TRUE(exporter.result().succeeded()) << exporter.result().error;
}

// This package is also the reproducible manual HDR monitor test. The assets
// move with the project and all outputs use the re-opened timeline snapshot.
TEST(HdrTest, PortableMixedTimelineSurvivesRelocationAndDrivesAllOutputs) {
    Folder folder;
    const auto package = folder.path / "Authoring.berg";
    fs::create_directories(package / "Media");
    MediaManifest media;
    auto add = [&](std::string id, fs::path path) {
        MediaManifestEntry item;
        item.id = id;
        item.name = path.filename().string();
        item.source = {MediaSource::Kind::Project, "Media/" + item.name};
        item.hasAudio = false;
        const bool still = path.extension() == ".png";
        item.duration = still ? 5. : .25;
        item.type = still ? ClipType::Image : ClipType::Video;
        fs::copy_file(path, package / item.source.path);
        return media.add(item);
    };
    ASSERT_TRUE(add("sdr", SDR_DEMO));
    ASSERT_TRUE(add("pq", HDR_FIXTURE));
    ASSERT_TRUE(add("hlg", HLG_FIXTURE));
    ASSERT_TRUE(add("white", HDR_PNG));
    const auto moving = folder.path / "marked-motion.mp4";
    ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(moving.string(), 1500));
    ASSERT_TRUE(add("motion", moving));
    ProjectFile document;
    document.colorSettings.video.mode = ProjectMode::Hdr;
    auto& timeline = document.timelines.emplace_back();
    timeline.id = "hdr-review";
    document.activeTimelineId = timeline.id;
    timeline.name = "SDR  /  PQ  /  HLG";
    timeline.width = 960;
    timeline.height = 540;
    timeline.fps = 24;
    timeline.settingsConfigured = true;
    timeline.tracks.reserve(7);
    const auto track = [&](const char* name) -> Track& {
        auto& t = timeline.tracks.emplace_back();
        t.id = name;
        t.name = name;
        t.muted = true;
        return t;
    };
    const auto addClip = [](Track& t, const std::string& id, int start, int length, ClipType type) -> Clip& {
        auto& c = t.clips.emplace_back();
        c.id = id + "-clip";
        c.mediaRef = isTitle(type) ? "graphic:" + c.id : id;
        c.startFrame = start;
        c.durationFrames = length;
        c.mediaType = c.sourceClipType = type;
        c.audioSelection.mode = AudioSelection::Mode::Disabled;
        if (type == ClipType::Video) {
            c.speed = 6. / length;
        }
        return c;
    };
    auto& heading = addClip(track("Reference"), "header", 0, 216, ClipType::Text);
    heading.textContent = "HDR     /     GRAPHICS WHITE   203 nit      +      PEAK   1000 nit";
    heading.textStyle = JsonValue{{"fontSize", 20}, {"fontFamily", "Segoe UI"}, {"color", "#A6DFFD"}};
    heading.transform.centerY = .08;
    auto& labels = track("Signal");
    for (int i = 0; i < 3; ++i) {
        auto& c = addClip(labels, "label" + std::to_string(i), i * 72, 72, ClipType::Subtitle);
        c.textContent = std::array{
            "01     SDR     /     Rec.709", "02     PQ     /     BT.2020", "03     HLG     /     BT.2020"
        }[i];
        c.textStyle = JsonValue{{"fontSize", 28}, {"fontFamily", "Segoe UI"}};
        timeline.markers.push_back({c.id + "-marker", *c.textContent, c.startFrame});
    }
    auto& pip = addClip(track("Reverse PQ"), "motion", 12, 48, ClipType::Video);
    pip.reverse = pip.blendFrames = true;
    pip.effects = JsonValue::parse(
        R"([{"type":"video.colorGrade","schemaVersion":1,"params":{"exposure":{"value":0.5}}}])"
    );
    pip.transform.width = pip.transform.height = .22;
    pip.transform.centerX = .29;
    pip.transform.centerY = .5;
    auto& graphic = addClip(track("White 50%"), "white", 0, 216, ClipType::Image);
    graphic.transform.width = graphic.transform.height = .095;
    graphic.transform.centerX = .5;
    graphic.transform.centerY = .5;
    for (int i : {2, 1, 0}) {
        const auto id = std::array{"sdr", "pq", "hlg"}[i];
        auto& c = addClip(track(id), id, i ? i * 72 - 12 : 0, i == 1 ? 96 : 84, ClipType::Video);
        c.transform.width = .9;
        c.transform.height = .68;
        c.transform.centerY = .48;
        if (i) {
            c.opacityTrack = KeyframeTrackPayload{JsonValue::parse(
                R"({"keyframes":[{"frame":0,"value":0.0,"interpolationOut":"linear"},{"frame":23,"value":1.0}]})"
            )};
        }
    }
    VideoProject original;
    std::string error;
    ASSERT_TRUE(original.editor().replaceDocument(document, media, package.string(), &error)) << error;
    ASSERT_TRUE(original.save(&error)) << error;
    const auto moved = folder.path / "Mixed.berg";
    fs::copy(package, moved, fs::copy_options::recursive);
    VideoProject project;
    ASSERT_TRUE(project.loadPackage(moved.string(), &error)) << error;
    ASSERT_EQ(project.editor().project().colorSettings, document.colorSettings);
    ASSERT_EQ(project.editor().activeTimeline()->totalFrames(), 216);
    for (const auto& asset : project.editor().assets()) {
        ASSERT_FALSE(asset.missing);
        EXPECT_EQ(fs::path(asset.path).parent_path().parent_path().filename(), moved.filename());
    }
    auto request = stairs(folder.path);
    request.snapshot = project.snapshot();
    if (std::getenv("BERG_TEST_HDR_HW")) {
        request.configuration->hardwareDecode = true;
        request.configuration->allowDecodeFallback = false;
    }
    auto& outputs = request.configuration->targets;
    outputs.erase(outputs.begin() + 2);
    for (auto& target : outputs) {
        auto name = target.delivery.standard == VideoStandard::Pq    ? "Mixed-PQ.mp4"
                    : target.delivery.standard == VideoStandard::Hlg ? "Mixed-HLG.mp4"
                                                                     : "Mixed-SDR.mp4";
        target.outputPath = (folder.path / name).string();
    }
    auto preflight = ExportEngine::preflight(request);
    ASSERT_TRUE(preflight.ok()) << preflight.errors.front().reason;
    CompositionPlan plan;
    ASSERT_TRUE(CompositionBuilder::build(project.snapshot(), plan, &error)) << error;
    CompositionExecutor executor;
    ASSERT_TRUE(executor.open(plan, {}));
    for (int i : {0, 23, 71, 72, 99, 143, 144, 215, 0}) {
        auto sample = executor.videoFrame(i, {9});
        ASSERT_TRUE(sample) << sample.error;
        ASSERT_GE(sample.value.layers.size(), 4u);
    }
    if (!std::getenv("BERG_KEEP_HDR_SAMPLES")) {
        return;
    }
    ExportEngine exporter;
    ASSERT_TRUE(exporter.start(request, &error)) << error;
    exporter.wait();
    auto result = exporter.result();
    ASSERT_TRUE(result.succeeded()) << result.stage << " " << result.error;
    ASSERT_EQ(result.targets.size(), 3);
    for (const auto& target : outputs) {
        auto reader = media_source::createMediaSource();
        media_source::SourceConfig input;
        input.path = target.outputPath;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        ASSERT_TRUE(reader->open(input));
        for (int i : {0, 23, 71, 72, 99, 143, 144, 215}) {
            auto sample = reader->videoFrame({i, {1, 24}}, {1});
            ASSERT_TRUE(sample) << sample.error;
            const auto& frame = *sample.value.frame;
            ASSERT_TRUE(frame.sourceColor());
            EXPECT_EQ(frame.spec().bitDepth, target.bitDepth);
            EXPECT_EQ(frame.spec().colorTransfer, videoTransfer(target.delivery.standard));
            EXPECT_TRUE(frame.sourceColor()->dynamic.empty());
        }
    }
}

TEST(HdrTest, SdrReferenceHasExactLimitedNeutralSteps) {
    media_source::SourceConfig input;
    for (const char* reference : {HEISENBERG_TEST_SDR_GRAY, SDR_DEMO}) {
        input.path = reference;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        auto source = media_source::createMediaSource();
        ASSERT_TRUE(source->open(input));
        constexpr std::array<int, 8> expected{16, 24, 40, 64, 96, 128, 192, 235};
        for (int i : {0, 5}) {
            auto sample = source->videoFrame({i, {1, 24}}, {1});
            ASSERT_TRUE(sample) << sample.error;
            const auto& frame = *sample.value.frame->get();
            ASSERT_EQ(frame.format, AV_PIX_FMT_YUV420P);
            ASSERT_EQ(frame.width, input.path == SDR_DEMO ? 320 : 160);
            const int patch = frame.width / 8;
            for (int y = 0; y < frame.height; ++y) {
                for (int x = 0; x < frame.width; ++x) {
                    ASSERT_EQ(frame.data[0][y * frame.linesize[0] + x], expected[x / patch]);
                }
                for (int p : {1, 2}) {
                    for (int x = 0; x < frame.width / 2; ++x) {
                        ASSERT_EQ(frame.data[p][(y / 2) * frame.linesize[p] + x], 128);
                    }
                }
            }
        }
    }
}

TEST(HdrTest, MixedCrossfadesRemainLinearAcrossPlaybackAndSeek) {
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    const std::array<const char*, 3> paths{HEISENBERG_TEST_SDR_GRAY, HDR_FIXTURE, HLG_FIXTURE};
    for (int pair = 0; pair < 3; ++pair) {
        Timeline timeline;
        timeline.id = "crossfade";
        timeline.fps = 24;
        timeline.width = 320;
        timeline.height = 192;
        MediaManifest media;
        for (int i = 0; i < 2; ++i) {
            auto& track = timeline.tracks.emplace_back();
            track.id = i ? "bottom" : "top";
            auto& clip = track.clips.emplace_back();
            clip.id = track.id + "clip";
            clip.durationFrames = 6;
            clip.mediaRef = clip.id + "asset";
            if (!i) {
                clip.opacityTrack = KeyframeTrackPayload{JsonValue::parse(
                    R"({"keyframes":[{"frame":0,"value":0.0,"interpolationOut":"linear"},{"frame":5,"value":1.0}]})"
                )};
            }
            MediaManifestEntry entry;
            entry.id = clip.mediaRef;
            entry.duration = .25;
            entry.source.path = paths[(pair + i) % 3];
            ASSERT_TRUE(media.add(entry));
        }
        auto settings = newProjectColorSettings();
        settings.video.mode = ProjectMode::Hdr;
        CompositionPlan plan;
        ASSERT_TRUE(CompositionBuilder::build(timeline, media, "", settings, plan, &error)) << error;
        CompositionExecutor executor;
        ASSERT_TRUE(executor.open(plan, {}));
        std::array<float, 6> ramp{};
        uint64_t generation = 0;
        for (int frame : {0, 1, 2, 3, 4, 5, 1, 4, 2, 2}) {
            auto sample = executor.videoFrame(frame, {++generation});
            ASSERT_TRUE(sample) << sample.error;
            auto working = engine.render(picture(sample.value), &error);
            ASSERT_TRUE(working) << error;
            auto rgb = engine.download(working, DownloadFormat::RgbaFloat, &error);
            ASSERT_TRUE(rgb) << error;
            const auto* pixel = reinterpret_cast<float*>(rgb->data[0] + 96 * rgb->linesize[0]) + 260 * 4;
            if (generation <= 6) {
                ramp[frame] = pixel[0];
            } else {
                EXPECT_FLOAT_EQ(pixel[0], ramp[frame]);
            }
            EXPECT_NEAR(pixel[0], pixel[1], 0.002 * std::max(1.f, pixel[0]));
            EXPECT_NEAR(pixel[0], pixel[2], 0.002 * std::max(1.f, pixel[0]));
        }
        EXPECT_GT(std::max(ramp[0], ramp[5]), 1.f);
        EXPECT_GT(std::abs(ramp[0] - ramp[5]), 0.5f);
        for (int i = 1; i < 5; ++i) {
            const auto expected = std::lerp(ramp[0], ramp[5], i / 5.f);
            EXPECT_NEAR(ramp[i], expected, std::max(0.002f, expected * 0.002f)) << pair << " " << i;
        }
    }
}

TEST(HdrTest, GradedHlgUsesDeclaredDomainsAndKeepsHighlightsAfterScaleAndSeek) {
    VideoProject project;
    auto& editor = project.editor();
    editor.setProfile(TimelineSettings::fromTimelineSettings(160, 96, 24));
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    ASSERT_TRUE(editor.setColorSettings(settings).changed());
    std::string error;
    ASSERT_TRUE(editor.importMedia(HLG_FIXTURE, &error)) << error;
    auto placed = editor.placeClip(editor.manifest().entries().front().id, 0, 6);
    ASSERT_TRUE(placed.changed()) << placed.message;
    auto grade = JsonValue::parse(R"([
        {"type":"video.basicGrade","params":{"exposure":{"value":0.25},"contrast":{"value":1.1}}},
        {"type":"video.blur","params":{"radius":{"value":2}}}
    ])");
    ASSERT_TRUE(editor.setClipEffects(placed.affectedIds.back(), grade).changed());
    CompositionPlan plan;
    ASSERT_TRUE(CompositionBuilder::build(project.snapshot(), plan, &error)) << error;
    CompositionExecutor executor;
    CompositionExecutor::Options options;
    options.historyFrames = 6;
    ASSERT_TRUE(executor.open(plan, options));
    RenderEngine engine;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    PlaceboConverter converter;
    std::vector<uint16_t> reference;
    uint64_t generation = 0;
    for (int index : {0, 4, 1, 0}) {
        auto sample = executor.videoFrame(index, {++generation});
        ASSERT_TRUE(sample) << sample.error;
        auto output = engine.renderOutput(picture(sample.value), color::videoOutput(settings, false), &error);
        ASSERT_TRUE(output) << error;
        ASSERT_EQ(output.colorPlan().inputs.size(), 1u);
        const auto& source = output.colorPlan().inputs.front();
        EXPECT_EQ(source.original->generation, generation);
        std::vector<effects::ColorTransfer> domains;
        for (size_t i = 0; i < source.steps.size(); ++i) {
            const auto& step = source.steps[i];
            if (i) {
                EXPECT_EQ(step.input, source.steps[i - 1].output);
            }
            if (step.transform == color::Transform::Grade) {
                EXPECT_EQ(step.owner, color::TransformOwner::Berg);
                EXPECT_EQ(step.input, step.output);
                domains.push_back(step.input.transfer);
            }
            if (step.input.transfer != step.output.transfer) {
                EXPECT_EQ(step.owner, color::TransformOwner::OpenColorIO);
            }
        }
        using T = effects::ColorTransfer;
        EXPECT_EQ(domains, (std::vector{T::linear, T::acescct, T::linear}));
        EXPECT_EQ(source.steps.back().output, output.colorPlan().steps.front().input);
        auto plane = VideoEncoder::reserveInput(160, 96, true, VideoStandard::Pq);
        converter.download(output, *plane);
        auto* row = reinterpret_cast<uint16_t*>(plane->data[0] + 48 * plane->linesize[0]);
        for (int x = 30; x < 160; x += 20) {
            EXPECT_GT(row[x], row[x - 20]);
        }
        EXPECT_GT(row[150] >> 6, 680);
        auto* uv = reinterpret_cast<uint16_t*>(plane->data[1] + 8 * plane->linesize[1]);
        EXPECT_GT(uv[90] >> 6, 512);
        EXPECT_LT(uv[91] >> 6, 512);
        std::vector<uint16_t> actual(row, row + 160);
        if (reference.empty()) {
            reference = actual;
        } else {
            EXPECT_EQ(reference, actual);
        }
    }
}

TEST(HdrTest, FullHalfQuarterPreviewsPreserveLuminanceAndDeliveryBytes) {
    for (const auto* path : {HDR_FIXTURE, HLG_FIXTURE}) {
        VideoProject project;
        auto& editor = project.editor();
        editor.setProfile(TimelineSettings::fromTimelineSettings(320, 192, 24));
        std::string error;
        ASSERT_TRUE(editor.importMedia(path, &error)) << error;
        ASSERT_EQ(editor.project().colorSettings.video.mode, ProjectMode::Sdr);
        auto settings = newProjectColorSettings();
        settings.video.mode = ProjectMode::Hdr;
        ASSERT_TRUE(editor.setColorSettings(settings).changed());
        ASSERT_TRUE(editor.placeClip(editor.manifest().entries().front().id, 0, 6).changed());
        CompositionPlan plan;
        ASSERT_TRUE(CompositionBuilder::build(project.snapshot(), plan, &error)) << error;
        CompositionExecutor executor;
        ASSERT_TRUE(executor.open(plan, {}));
        auto sample = executor.videoFrame(0, {1});
        ASSERT_TRUE(sample);
        RenderEngine engine;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        PlaceboConverter converter;
        auto delivery = [&] {
            auto output =
                engine.renderOutput(picture(sample.value), color::videoOutput(settings, false), &error);
            if (!output) {
                throw std::runtime_error(error);
            }
            auto planes = VideoEncoder::reserveInput(320, 192, false, VideoStandard::Pq);
            converter.download(output, *planes);
            return planes;
        };
        const auto before = delivery();
        std::array<float, 8> reference;
        for (auto divisor : {1u, 2u, 4u, 1u}) {
            auto req = picture(sample.value);
            req.requireResolvedInput = false;
            req.previewDivisor = divisor;
            auto choice = color::videoOutput(settings, true);
            choice.video.dither = false;
            auto preview = engine.renderOutput(req, choice, &error);
            ASSERT_TRUE(preview) << error;
            EXPECT_EQ(preview.extent().width, 320 / divisor);
            EXPECT_EQ(preview.extent().height, 192 / divisor);
            auto linear = engine.download(preview, DownloadFormat::RgbaFloat, &error);
            ASSERT_TRUE(linear) << error;
            auto* row = reinterpret_cast<float*>(linear->data[0] + (96 / divisor) * linear->linesize[0]);
            for (int i = 0; i < 8; ++i) {
                const float value = row[((i * 40 + 20) / divisor) * 4];
                if (divisor == 1) {
                    reference[i] = value;
                } else {
                    EXPECT_NEAR(value, reference[i], std::max(0.0005f, reference[i] * 0.01f)) << i;
                }
            }
            if (divisor == 1) {
                auto sdr = VideoEncoder::reserveInput(320, 192, false, VideoStandard::Sdr);
                converter.download(preview, *sdr);
                auto* luma = sdr->data[0] + 96 * sdr->linesize[0];
                for (int x = 60; x < 320; x += 40) {
                    EXPECT_GT(luma[x], luma[x - 40]) << path << " " << x;
                }
                for (int p : {1, 2}) {
                    for (int x = 10; x < 160; x += 20) {
                        EXPECT_NEAR(sdr->data[p][48 * sdr->linesize[p] + x], 128, 1);
                    }
                }
            }
        }
        auto after = delivery();
        for (int p = 0; p < 3; ++p) {
            for (int y = 0; y < (p ? 96 : 192); ++y) {
                ASSERT_EQ(
                    std::memcmp(
                        before->data[p] + y * before->linesize[p], after->data[p] + y * after->linesize[p],
                        p ? 320 : 640
                    ),
                    0
                );
            }
        }
    }
}

TEST(HdrTest, SourceMonitorUsesTheSameFieldOverridesAsTheComposition) {
    CompositionExecutor executor;
    ASSERT_TRUE(executor.openSource(HDR_FIXTURE, {}));
    auto packet = executor.videoFrame(0);
    ASSERT_TRUE(packet);
    const auto& f = packet.value;
    auto plan = *f.plan;
    plan.colorSettings = newProjectColorSettings();
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    RenderRequest req;
    req.sourceMode = f.sourceMode;
    req.source = f.source;
    req.clipId = f.clipId;
    req.plan = &plan;
    req.settings = f.settings;
    req.sourceId = "media-id";
    auto readPixel = [&]() {
        auto frame = engine.renderOutput(req, color::videoOutput(plan.colorSettings, req.sourceMode), &error);
        if (!frame) {
            throw std::runtime_error(error);
        }
        auto data = engine.download(frame, DownloadFormat::RgbaFloat, &error);
        if (!data) {
            throw std::runtime_error(error);
        }
        return reinterpret_cast<float*>(data->data[0] + 80 * data->linesize[0])[260 * 4];
    };
    const auto base = readPixel();
    plan.colorSettings.video.inputs["media-id"].range = AVCOL_RANGE_JPEG;
    const auto corrected = readPixel();
    EXPECT_NE(corrected, base);
    req.sourceMode = false;
    req.sourceId.clear();
    plan.tracks[0].clips[0].mediaRef = "media-id";
    EXPECT_FLOAT_EQ(corrected, readPixel());
    plan.colorSettings.video.inputs.clear();
    EXPECT_FLOAT_EQ(base, readPixel());
    EXPECT_EQ(f.source->spec().colorRange, AVCOL_RANGE_MPEG);
}

std::shared_ptr<VideoFrame> floatPatches(std::vector<float> values, AVColorTransferCharacteristic transfer) {
    auto f = std::shared_ptr<AVFrame>(av_frame_alloc(), [](auto* p) { av_frame_free(&p); });
    f->width = int(values.size()) * 32;
    f->height = 64;
    f->format = AV_PIX_FMT_RGBAF32;
    f->pts = 12;
    f->time_base = {1, 24};
    f->color_range = AVCOL_RANGE_JPEG;
    f->colorspace = AVCOL_SPC_RGB;
    f->color_primaries = AVCOL_PRI_BT2020;
    f->color_trc = transfer;
    if (av_frame_get_buffer(f.get(), 32) < 0) {
        throw std::bad_alloc();
    }
    for (int y = 0; y < f->height; ++y) {
        auto* row = reinterpret_cast<float*>(f->data[0] + f->linesize[0] * y);
        for (int x = 0; x < f->width; ++x) {
            row[4 * x] = row[4 * x + 1] = row[4 * x + 2] = values[x / 32];
            row[4 * x + 3] = 1;
        }
    }
    auto frame = VideoFrame::decoded(f, {}, 2, 4);
    frame->bindSource(8, 4);
    return frame;
}

TEST(HdrTest, FloatHandoffAndTraceHaveOneDisplayTransformPerSink) {
    CompositionPlan plan;
    plan.colorSettings = newProjectColorSettings();
    plan.colorSettings.video.mode = ProjectMode::Hdr;
    plan.settings = TimelineSettings::fromTimelineSettings(128, 64, 24);
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    RenderRequest req;
    req.sourceMode = true;
    req.settings = plan.settings;
    req.sourceId = "gray";
    req.plan = &plan;
    const std::array<double, 4> luminance{100, 203, 1000, 4000};
    std::vector<float> signals;
    for (double nits : luminance) {
        const auto y = std::pow(nits / 10000, 2610. / 16384);
        signals.push_back(
            float(std::pow((3424. / 4096 + 2413. / 128 * y) / (1 + 2392. / 128 * y), 2523. / 32))
        );
    }
    req.source = floatPatches(signals, AVCOL_TRC_SMPTE2084);
    const auto working = engine.render(req, &error);
    ASSERT_TRUE(working) << error;
    EXPECT_FALSE(working.outputReady());
    const auto target = color::videoOutput(plan.colorSettings, false);
    auto output = engine.output(working, target, &error);
    ASSERT_TRUE(output) << error;
    EXPECT_TRUE(output.outputReady());
    EXPECT_FALSE(output.encoded());
    const auto& trace = output.colorPlan();
    ASSERT_EQ(trace.inputs.size(), 1u);
    EXPECT_EQ(trace.inputs.front().media, "gray");
    ASSERT_NE(trace.inputs.front().original, nullptr);
    EXPECT_EQ(trace.inputs.front().original->identity, req.source->sourceColor()->identity);
    EXPECT_EQ(trace.inputs.front().original->generation, 4);
    EXPECT_EQ(trace.inputs.front().original->sourceVersion, 8);
    EXPECT_EQ(trace.result().scale, color::SignalScale::Nits203);
    EXPECT_EQ(trace.result().primaries, effects::ColorPrimaries::bt2020);
    EXPECT_EQ(trace.steps.back().transform, color::Transform::ScaleVideo);
    for (auto encoding :
         {color::SurfaceEncoding::Sdr, color::SurfaceEncoding::Pq, color::SurfaceEncoding::Hlg,
          color::SurfaceEncoding::ScRgb}) {
        const auto file = encoding != color::SurfaceEncoding::ScRgb;
        auto steps = trace.adapt(encoding, file);
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[0].transform, color::Transform::MapAndEncode);
        EXPECT_EQ(steps[1].input, steps[0].output);
        EXPECT_EQ(steps[1].output.range, file ? ColorRange::Limited : ColorRange::Full);
        if (!file) {
            EXPECT_EQ(steps[1].output.scale, color::SignalScale::Nits80);
        }
    }
    EXPECT_FALSE(engine.output(output, target, &error));
    auto pixels = engine.download(output, DownloadFormat::RgbaFloat, &error);
    ASSERT_TRUE(pixels) << error;
    auto* row = reinterpret_cast<float*>(pixels->data[0] + 32 * pixels->linesize[0]);
    for (int i = 0; i < 4; ++i) {
        double peakError = 0;
        for (int c = 0; c < 3; ++c) {
            const double nits = row[(32 * i + 16) * 4 + c] * 203;
            peakError = std::max(peakError, std::abs(nits / luminance[i] - 1));
            EXPECT_NEAR(nits, luminance[i], luminance[i] * 0.01);
        }
        std::cout << "PQ " << luminance[i] << " nit max RGB error " << 100 * peakError << "%\n";
        EXPECT_FLOAT_EQ(row[(32 * i + 16) * 4 + 3], 1);
    }
    auto aces = plan.colorSettings;
    aces.previewOutput.view = color::kAcesOutputView;
    auto encoded = engine.output(working, color::videoOutput(aces, true), &error);
    ASSERT_TRUE(encoded) << error;
    EXPECT_TRUE(encoded.encoded());
    EXPECT_EQ(encoded.colorPlan().steps.back().transform, color::Transform::DisplayView);
    EXPECT_THROW(encoded.colorPlan().adapt(color::SurfaceEncoding::Pq, true), std::invalid_argument);
    EXPECT_EQ(encoded.colorPlan().adapt(color::SurfaceEncoding::Sdr, false).size(), 1u);
}

TEST(HdrTest, OnlyResolvedLegacyPreviewPreservesCodesInItsTrace) {
    ColorOutputRequest request{
        color::kExportDisplay, color::kColorimetricView, {}, ColorOutputIntent::CodePreserving
    };
    color::TransformPlan trace;
    trace.prepareOutput(request);
    auto preview = trace.adapt(color::SurfaceEncoding::Sdr, false);
    ASSERT_EQ(preview.size(), 1u);
    EXPECT_EQ(preview.front().transform, color::Transform::PresentCodes);
    EXPECT_EQ(preview.front().input.transfer, effects::ColorTransfer::gamma24);
    EXPECT_EQ(preview.front().output.transfer, effects::ColorTransfer::srgb);
    EXPECT_EQ(
        trace.adapt(color::SurfaceEncoding::Sdr, true).front().transform, color::Transform::QuantizeYuv
    );
    request.view = color::kAcesOutputView;
    color::TransformPlan aces;
    aces.prepareOutput(request);
    EXPECT_EQ(
        aces.adapt(color::SurfaceEncoding::Sdr, false).front().transform, color::Transform::AdaptDisplay
    );
}

TEST(HdrTest, SceneExposureAndSeparateHdrPrimaries) {
    color::ColorConfiguration config;
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    auto linear = floatPatches({1, 1}, AVCOL_TRC_LINEAR);
    auto& o = settings.video.inputs["exr"];
    o.exposureStops = -1;
    settings.inputColorSpaces["exr"] = "ACEScg";
    auto layer = color::resolveLayer(config, *linear, &settings, "exr", ClipType::Image);
    EXPECT_TRUE(layer.scene);
    EXPECT_DOUBLE_EQ(layer.gain, 1.015);
    o.reference = InputReference::Display;
    auto manual = color::resolveLayer(config, *linear, &settings, "exr", ClipType::Image);
    EXPECT_FALSE(manual.scene);
    EXPECT_DOUBLE_EQ(manual.gain, 0.5);
    for (auto space : {"sRGB Encoded P3-D65", "Gamma 2.2 Rec.709 - Display", "Rec.1886 Rec.2020 - Display"}) {
        auto graphic = color::resolveLayer(config, *linear, &settings, "graphic", ClipType::Image, space);
        EXPECT_DOUBLE_EQ(graphic.gain, 2.03) << space;
        auto ordinary = color::resolveLayer(config, *linear, &settings, "footage", ClipType::Video, space);
        EXPECT_DOUBLE_EQ(ordinary.gain, 1) << space;
    }
    ColorSettings saved;
    ASSERT_TRUE(decodeColorSettings(encodeColorSettings(settings), saved));
    EXPECT_EQ(saved, settings);
    o.exposureStops = 17;
    EXPECT_FALSE(validateColorSettings(settings));
    settings.video.inputs.clear();
    for (auto trc : {AVCOL_TRC_SMPTE2084, AVCOL_TRC_ARIB_STD_B67}) {
        auto frame = floatPatches({0.5f, 1}, trc);
        for (auto primary : {AVCOL_PRI_BT709, AVCOL_PRI_SMPTE432}) {
            settings.video.inputs["source"].primaries = primary;
            auto input = color::resolveLayer(config, *frame, &settings, "source", ClipType::Video);
            const std::string space = primary == AVCOL_PRI_BT709 ? "Linear Rec.709 (sRGB)" : "Linear P3-D65";
            ASSERT_EQ(input.linearPrimaries, space);
            float src[]{0.5f, 0.4f, 0.3f, 0.25f}, test[]{0.5f, 0.4f, 0.3f, 0.25f};
            config.processor(input.selection.colorSpace, color::kLinearVideo).applyRGBA(src, 1);
            config.processor(space, color::kWorkingSpace).applyRGBA(src, 1);
            config.processor(input.selection.colorSpace, color::kWorkingSpace, 1, input.linearPrimaries)
                .applyRGBA(test, 1);
            for (int c = 0; c < 4; ++c) {
                EXPECT_NEAR(src[c], test[c], 0.0001);
            }
            EXPECT_EQ(frame->spec().colorPrimaries, AVCOL_PRI_BT2020);
        }
    }
}

TEST(HdrTest, DecodeStairsAndSeek) {
    media_source::SourceConfig input;
    input.path = HDR_FIXTURE;
    input.version = 17;
    input.historyFrames = 6;
    input.audio = {48000, 2, ChannelLayout::Stereo};
    auto software = media_source::createMediaSource();
    ASSERT_TRUE(software->open(input));
    input.hardware = true;
    input.allowFallback = false;
    auto gpu = media_source::createMediaSource();
    if (!gpu->open(input)) {
        GTEST_SKIP() << "No D3D11VA device";
    }
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    auto render = [&](const std::shared_ptr<VideoFrame>& source) {
        RenderRequest req;
        req.source = source;
        req.sourceMode = true;
        req.settings = TimelineSettings::fromTimelineSettings(320, 192, 24);
        ColorOutputRequest output;
        output.colorSpace = "Rec.2100-PQ - Display";
        auto image = engine.renderOutput(req, output, &error);
        if (!image) {
            throw std::runtime_error(error);
        }
        return engine.download(image, DownloadFormat::RgbaFloat, &error);
    };
    uint64_t generation = 0;
    for (int i : {0, 1, 5, 3, 1, 1, 0}) {
        media_source::Context context{++generation};
        auto cpuFrame = software->videoFrame({i, {1, 24}}, context);
        auto hwFrame = gpu->videoFrame({i, {1, 24}}, context);
        ASSERT_TRUE(cpuFrame) << cpuFrame.error;
        ASSERT_TRUE(hwFrame) << hwFrame.error;
        auto a = cpuFrame.value.frame, b = hwFrame.value.frame;
        for (auto& f : {a, b}) {
            EXPECT_EQ(f->spec().colorTransfer, AVCOL_TRC_SMPTE2084);
            EXPECT_EQ(f->spec().colorSpace, AVCOL_SPC_BT2020_NCL);
            EXPECT_EQ(f->spec().colorPrimaries, AVCOL_PRI_BT2020);
            EXPECT_EQ(f->spec().colorRange, AVCOL_RANGE_MPEG);
            EXPECT_EQ(f->spec().bitDepth, 10);
            ASSERT_NE(f->sourceColor(), nullptr);
            EXPECT_EQ(f->sourceColor()->sourceVersion, 17);
            EXPECT_EQ(f->sourceColor()->generation, generation);
            EXPECT_EQ(f->sourceColor()->sourcePts, f->pts());
        }
        EXPECT_EQ(a->spec().chromaLocation, b->spec().chromaLocation);
        EXPECT_EQ(a->pts(), b->pts());
        EXPECT_EQ(b->spec().softwareFormat, AV_PIX_FMT_P010LE);
        auto cpu = render(a), hw = render(b);
        ASSERT_TRUE(cpu && hw) << error;
        for (int x = 20; x < 320; x += 40) {
            for (int c = 0; c < 3; ++c) {
                auto channel = [&](auto f) {
                    return reinterpret_cast<float*>(f->data[0] + 80 * f->linesize[0])[x * 4 + c];
                };
                EXPECT_NEAR(channel(cpu), channel(hw), 2.0 / 1023);
                EXPECT_NEAR(channel(cpu), 120.0 * (x / 40) / 876, 2.0 / 1023);
            }
        }
    }
}

TEST(HdrTest, HardwareP010WithoutReadback) {
    Folder folder;
    auto request = stairs(folder.path);
    auto& config = *request.configuration;
    config.targets.resize(1);
    auto& t = config.targets.front();
    t.backend = EncoderBackend::Auto;
    t.bitRate = 3000000;
    t.crf.reset();
    auto report = ExportEngine::preflight(request);
    if (!report.ok()) {
        GTEST_SKIP() << report.errors.front().reason;
    }
    ExportEngine engine;
    std::string error;
    ASSERT_TRUE(engine.start(request, &error)) << error;
    engine.wait();
    ASSERT_TRUE(engine.result().succeeded()) << engine.result().stage << " " << engine.result().error;
    EXPECT_EQ(engine.progress().readbackBytes, 0);
    ASSERT_EQ(engine.result().targets.size(), 1u);
    std::cout << "Hardware P010 " << engine.result().targets.front().encoder << std::endl;
    verifyOutput(t);
}
} // namespace
