#include "../HdrMotionFixture.hpp"
#include <RenderEngine/Backend/RenderBackendAccess.hpp>
#include <iostream>
#include <cmath>
#include <cstdlib>
#include <Resources/Runtime/GpuRuntime.hpp>
#include <Preview/IPreviewer.hpp>
#include <Output/OutputSystem.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <Export/ExportSession.hpp>
#include <Export/Consumer/IExportConsumer.hpp>
#include <Export/Output/StagedOutput.hpp>
#include <Export/Pipeline/ExportPipeline.hpp>
#include <Export/Progress/ExportProgressTracker.hpp>
#include <Export/Configuration/ExportPreflight.hpp>
#include <filesystem>
#include <future>
#include <Resources/ResourceSystem.hpp>
#include <Media/MediaSource/MediaSourceFactory.hpp>
#include <RenderEngine/RenderEngine.hpp>
#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>
#include <Media/Encoder/VideoEncoder.hpp>
#include <gtest/gtest.h>

namespace {
using namespace heisenberg;
using namespace heisenberg::resource;
using namespace heisenberg::renderer;
class ResourceInterop : public testing::TestWithParam<bool> {};
TEST_P(ResourceInterop, DecodeAndCompareWithSoftware) {
    const bool cross = GetParam();
    auto devices = heisenberg::renderer::createGpuDeviceProvider()->enumerate(false);
    ResourceConfig config;
    for (auto& gpu : devices) {
        if (gpu.software || !gpu.matched) continue;
        if (gpu.discrete)
            config.render = {Policy::Require, gpu.id};
        else
            config.decode = {Policy::Require, gpu.id};
    }
    if (cross && (!config.decode.id || !config.render.id))
        GTEST_SKIP() << "Needs integrated and discrete adapters";
    if (!cross) {
        if (!config.render.id) config.render = config.decode;
        if (!config.render.id) GTEST_SKIP() << "Needs a matched adapter";
        config.decode = config.render;
        config.host = false;
    }
    ResourceSystem resources(config, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.sample();
    auto verify = [&](bool tenBit) {
        int width = tenBit ? 320 : 160;
        int height = tenBit ? 192 : 90;
        media_source::SourceConfig input;
        input.path = tenBit ? RESOURCE_P010 : HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        input.hardware = true;
        input.allowFallback = false;
        auto hw = media_source::createMediaSource();
        ASSERT_TRUE(hw->open(input));
        input.hardware = false;
        auto cpu = media_source::createMediaSource();
        ASSERT_TRUE(cpu->open(input));
        RenderEngine renderer;
        std::string error;
        ASSERT_TRUE(renderer.initialize(&error)) << error;
        auto vk = resources.videoDevice(Api::Vulkan);
        ASSERT_EQ(vk.value.key().id, config.render.id);
        for (int frame : {0, 1, 12, 30, 5}) {
            auto sample = hw->videoFrame({frame, {1, 24}});
            ASSERT_TRUE(sample) << sample.error;
            ASSERT_EQ(hw->info().adapter, config.decode.id);
            ASSERT_EQ(hw->info().backend, media_source::Backend::D3D11VA);
            auto reference = cpu->videoFrame({frame, {1, 24}});
            ASSERT_TRUE(reference) << reference.error;
            EXPECT_TRUE(sample.value.covers({frame, {1, 24}}));
            EXPECT_FALSE(sample.value.begin < reference.value.begin);
            EXPECT_FALSE(reference.value.begin < sample.value.begin);
            auto render = [&](auto video) {
                RenderRequest req;
                req.source = video;
                req.sourceMode = true;
                req.settings = TimelineSettings::fromTimelineSettings(width, height, 24);
                auto working = renderer.render(req, &error);
                if (!working) throw std::runtime_error(error);
                auto out = renderer.output(working, {}, &error);
                if (!out) throw std::runtime_error(error);
                return renderer.download(out, DownloadFormat::RgbaFloat, &error);
            };
            auto actual = render(sample.value.frame);
            // A concurrent software reference render may update the last-input
            // snapshot. The shared test enforces its path by forbidding host transfer.
            if (cross) EXPECT_EQ(resources.snapshot().lastTransfer, Transfer::Host);
            auto expected = render(reference.value.frame);
            ASSERT_TRUE(actual && expected) << error;
            for (int y = 0; y < height; ++y) {
                auto* a = reinterpret_cast<float*>(actual->data[0] + y * actual->linesize[0]);
                auto* b = reinterpret_cast<float*>(expected->data[0] + y * expected->linesize[0]);
                for (int x = 0; x < width * 4; ++x)
                    ASSERT_NEAR(a[x], b[x], 0.008f) << frame << " " << x << " " << y;
            }
        }
        EXPECT_EQ(hw->statistics().fallbacks, 0);
    };
    if (cross) {
        verify(false);
        verify(true);
    } else {
        auto nv12 = std::async(std::launch::async, verify, false);
        verify(true);
        nv12.get();
    }
    EXPECT_GT(resources.snapshot().idleCpu, 0);
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
    for (auto& [key, account] : resources.snapshot().accounts) {
        EXPECT_EQ(account.tracked, 0);
        EXPECT_EQ(account.pending, 0);
    }
}

struct HdrOutput {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("berg-hdr-gpu-" + makeUuid());

    HdrOutput() {
        std::filesystem::create_directories(path);
    }

    ~HdrOutput() {
        if (std::getenv("BERG_KEEP_HDR_SAMPLES")) {
            std::cout << path.string() << std::endl;
        } else {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

TEST_P(ResourceInterop, UnpackedLosslessPqHlgAndSourceSideData) {
    const bool cross = GetParam();
    ResourceConfig policy;
    for (const auto& d : renderer::createGpuDeviceProvider()->enumerate(false)) {
        if (!d.matched || d.software) {
            continue;
        }
        if (d.discrete) {
            policy.render = {Policy::Require, d.id};
        } else {
            policy.decode = {Policy::Require, d.id};
        }
    }
    if (!cross) {
        if (!policy.render.id) {
            policy.render = policy.decode;
        }
        policy.decode = policy.render;
        policy.host = false;
    }
    if (!policy.render.id || !policy.decode.id) {
        GTEST_SKIP() << "Requires compatible D3D11VA and Vulkan devices";
    }
    ResourceSystem resources(policy, renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.start();
    HdrOutput files;
    const auto marked = (files.path / "marked.mp4").string();
    ASSERT_NO_FATAL_FAILURE(hdr_fixture::writeMarked(marked, 1200));
    {
        RenderEngine engine;
        std::string error;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        for (const std::string path : {std::string(HDR_FIXTURE), std::string(HLG_FIXTURE), marked}) {
            media_source::SourceConfig config;
            config.path = path;
            config.version = 23;
            config.audio = {48000, 2, ChannelLayout::Stereo};
            config.historyFrames = 6;
            auto cpu = media_source::createMediaSource(), gpu = media_source::createMediaSource();
            ASSERT_TRUE(cpu->open(config));
            config.hardware = true;
            config.allowFallback = false;
            ASSERT_TRUE(gpu->open(config));
            uint64_t generation = 0;
            double maximum = 0, referenceMaximum = 0;
            int channels = 0;
            for (int index : {0, 3, 1, 5, 2, 2, 4, 0}) {
                media_source::Context context{++generation};
                auto software = cpu->videoFrame({index, {1, 24}}, context);
                auto hardware = gpu->videoFrame({index, {1, 24}}, context);
                ASSERT_TRUE(software && hardware) << software.error << hardware.error;
                const auto& a = *software.value.frame;
                const auto& b = *hardware.value.frame;
                ASSERT_EQ(b.spec().softwareFormat, AV_PIX_FMT_P010LE);
                ASSERT_EQ(a.spec().softwareFormat, AV_PIX_FMT_YUV420P10LE);
                ASSERT_EQ(a.spec().bitDepth, 10);
                EXPECT_EQ(a.spec().bitDepth, b.spec().bitDepth);
                EXPECT_EQ(a.spec().colorSpace, b.spec().colorSpace);
                EXPECT_EQ(a.spec().colorPrimaries, b.spec().colorPrimaries);
                EXPECT_EQ(a.spec().colorTransfer, b.spec().colorTransfer);
                EXPECT_EQ(a.spec().colorRange, b.spec().colorRange);
                EXPECT_EQ(a.spec().chromaLocation, b.spec().chromaLocation);
                EXPECT_EQ(
                    a.spec().colorTransfer, path == HLG_FIXTURE ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_SMPTE2084
                );
                ASSERT_TRUE(a.sourceColor() && b.sourceColor());
                const auto& meta = *b.sourceColor();
                EXPECT_EQ(a.sourceColor()->sourcePts, meta.sourcePts);
                EXPECT_EQ(a.sourceColor()->mastering, meta.mastering);
                EXPECT_EQ(a.sourceColor()->sourceVersion, meta.sourceVersion);
                EXPECT_EQ(meta.sourceVersion, 23);
                EXPECT_EQ(meta.generation, generation);
                EXPECT_EQ(meta.stream, a.sourceColor()->stream);
                ASSERT_EQ(a.sourceColor()->dynamic.size(), meta.dynamic.size());
                if (path == marked && index != 2) {
                    ASSERT_EQ(meta.dynamic.size(), 1);
                    EXPECT_EQ(meta.dynamic[0].format, DynamicFormat::Hdr10Plus);
                    EXPECT_EQ(meta.dynamic[0].data, a.sourceColor()->dynamic[0].data);
                } else {
                    EXPECT_TRUE(meta.dynamic.empty());
                }
                auto soft = RenderBackendAccess::readUnpacked(engine, a);
                auto hard = RenderBackendAccess::readUnpacked(engine, b);
                if (cross) {
                    EXPECT_EQ(resources.snapshot().lastTransfer, Transfer::Host);
                } else {
                    EXPECT_NE(resources.snapshot().lastTransfer, Transfer::Host);
                }
                for (int y : {32, 96, 160}) {
                    for (int x = 20; x < 320; x += 40) {
                        auto* left = reinterpret_cast<float*>(soft->data[0] + y * soft->linesize[0]) + 4 * x;
                        auto* right = reinterpret_cast<float*>(hard->data[0] + y * hard->linesize[0]) + 4 * x;
                        const double luma = (path == marked ? 320 + index * 64 : 120 * (x / 40)) / 876.;
                        const bool patch = path == HLG_FIXTURE && y < 64;
                        const double u = patch ? 60. / 896 : 0, v = patch ? -48. / 896 : 0;
                        const double expected[]{
                            luma + 1.4746 * v, luma - 0.16455313 * u - 0.57135313 * v, luma + 1.8814 * u
                        };
                        for (int c = 0; c < 3; ++c) {
                            maximum = std::max(maximum, std::abs(double(left[c]) - right[c]));
                            referenceMaximum = std::max(referenceMaximum, std::abs(expected[c] - left[c]));
                            ++channels;
                        }
                    }
                }
            }
            std::cout << "Unpack " << (cross ? "cross" : "shared") << " "
                      << std::filesystem::path(path).filename() << " channels=" << channels
                      << " max soft/hw=" << maximum << " CPU reference=" << referenceMaximum << std::endl;
            EXPECT_LE(maximum, 2. / 1023);
            EXPECT_LE(referenceMaximum, 2. / 1023);
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

void configureMain10(ExportSessionConfig& config, bool amd, bool hlg, const std::string& path) {
    Timeline timeline;
    timeline.id = "project";
    timeline.width = 320;
    timeline.height = 192;
    timeline.fps = 24;
    Track track;
    track.id = "video";
    track.muted = true;
    Clip clip;
    clip.id = "picture";
    clip.mediaRef = "source";
    clip.durationFrames = 6;
    track.clips.push_back(clip);
    timeline.tracks.push_back(track);
    MediaManifest manifest;
    MediaManifestEntry entry;
    entry.id = clip.mediaRef;
    entry.source.path = HDR_FIXTURE;
    entry.duration = 0.25;
    ASSERT_TRUE(manifest.add(entry));
    auto color = newProjectColorSettings();
    color.video.mode = ProjectMode::Hdr;
    std::string error;
    ASSERT_TRUE(CompositionBuilder::build(timeline, manifest, "", color, config.plan, &error)) << error;
    config.output.hardwareDecode = true;
    config.output.allowDecodeFallback = false;
    auto& target = config.output.targets.emplace_back();
    target.outputPath = path;
    target.audio.clear();
    target.backend = amd ? EncoderBackend::AMF : EncoderBackend::NVENC;
    target.allowSoftwareFallback = false;
    target.bitDepth = 10;
    target.delivery.standard = hlg ? VideoStandard::Hlg : VideoStandard::Pq;
    target.videoCodec = ExportVideoCodec::H265;
    target.bitRate = 3000000;
    target.bFrames = 0;
    target.threads = 2;
}

class Main10Delivery : public testing::TestWithParam<bool> {};

TEST_P(Main10Delivery, LosslessPqRampSurvivesActualD3D11AndSoftwareDecode) {
    const bool amd = GetParam();
    ResourceConfig policy;
    for (const auto& d : renderer::createGpuDeviceProvider()->enumerate(false)) {
        if (d.matched && !d.software && d.vendor == (amd ? 0x1002 : 0x10de)) {
            policy.render = policy.decode = {Policy::Require, d.id};
        }
    }
    if (!policy.render.id) {
        GTEST_SKIP() << "Needs " << (amd ? "AMD" : "NVIDIA") << " with Vulkan and D3D11";
    }
    policy.host = false;
    ResourceSystem resources(policy, renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.start();
    {
        CompositionPlan plan;
        plan.settings = TimelineSettings::fromTimelineSettings(896, 192, 24);
        plan.colorSettings = newProjectColorSettings();
        plan.colorSettings.video.mode = ProjectMode::Hdr;
        plan.colorSettings.video.peakNits = 10000;
        auto choice = color::videoOutput(plan.colorSettings, false);
        choice.video.dither = false;
        RenderEngine engine;
        std::string error;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        PlaceboConverter converter;
        for (bool hardware : {false, true}) {
            media_source::SourceConfig config;
            config.path = PQ_RAMP;
            config.hardware = hardware;
            config.allowFallback = false;
            config.audio = {48000, 2, ChannelLayout::Stereo};
            auto media = media_source::createMediaSource();
            ASSERT_TRUE(media->open(config));
            auto sample = media->videoFrame({0, {1, 24}});
            ASSERT_TRUE(sample) << sample.error;
            RenderRequest request;
            request.plan = &plan;
            request.settings = plan.settings;
            request.sourceMode = true;
            request.sourceId = "decoded";
            request.source = sample.value.frame;
            ASSERT_EQ(
                request.source->spec().softwareFormat, hardware ? AV_PIX_FMT_P010LE : AV_PIX_FMT_YUV420P10LE
            );
            auto raw = RenderBackendAccess::readUnpacked(engine, *request.source);
            ASSERT_TRUE(raw);
            auto* rgb = reinterpret_cast<float*>(raw->data[0] + 96 * raw->linesize[0]);
            double maxUnpack = 0;
            for (int x = 0; x <= 876; ++x) {
                for (int c = 0; c < 3; ++c) {
                    maxUnpack = std::max(maxUnpack, std::abs(rgb[4 * x + c] - x / 876.));
                }
            }
            EXPECT_LE(maxUnpack, 2. / 1023);
            auto frame = engine.renderOutput(request, choice, &error);
            ASSERT_TRUE(frame) << error;
            auto plane = VideoEncoder::reserveInput(896, 192, true, VideoStandard::Pq);
            converter.download(frame, *plane);
            auto* y = reinterpret_cast<uint16_t*>(plane->data[0] + 96 * plane->linesize[0]);
            int merges = 0, worst = 0;
            for (int x = 0; x <= 876; ++x) {
                worst = std::max(worst, std::abs((y[x] >> 6) - 64 - x));
                merges += x && y[x] <= y[x - 1];
                ASSERT_EQ(y[x] & 63, 0);
            }
            std::cout << "HEVC ramp " << (amd ? "AMD" : "NVIDIA") << (hardware ? " D3D11" : " software")
                      << " unpack max " << maxUnpack << " max code error " << worst << " merged " << merges
                      << " endpoints " << (y[0] >> 6) << "/" << (y[876] >> 6) << std::endl;
            EXPECT_EQ(y[0] >> 6, 64);
            EXPECT_EQ(y[876] >> 6, 940);
            EXPECT_LE(worst, 1);
            EXPECT_EQ(merges, 0);
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST_P(Main10Delivery, PqAndHlgUseP010WithoutPixelDownloads) {
    const bool amd = GetParam();
    ResourceConfig policy;
    for (const auto& d : renderer::createGpuDeviceProvider()->enumerate(false)) {
        if (d.matched && !d.software && d.vendor == (amd ? 0x1002 : 0x10de)) {
            policy.render = policy.decode = {Policy::Require, d.id};
        }
    }
    if (!policy.render.id) {
        GTEST_SKIP() << "Needs " << (amd ? "AMD" : "NVIDIA") << " with Vulkan and D3D11";
    }
    policy.host = false;
    ResourceSystem resources(policy, renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.start();
    HdrOutput files;
    for (bool hlg : {false, true}) {
        const std::string name = std::string(amd ? "amf" : "nvenc") + (hlg ? "-hlg.mp4" : "-pq.mp4");
        const auto path = (files.path / name).string();
        ExportSessionConfig config;
        ASSERT_NO_FATAL_FAILURE(configureMain10(config, amd, hlg, path));
        config.output.targets.front().adapterLuid = policy.render.id;
        ExportSession session(std::move(config));
        auto start = session.start().get();
        session.wait();
        const auto result = session.result();
        ASSERT_EQ(start.status, ExportStartStatus::Ready) << start.error << result.error;
        ASSERT_TRUE(result.succeeded()) << result.stage << " " << result.error;
        ASSERT_EQ(result.targets.size(), 1u);
        EXPECT_NE(start.resolved.targets.front().transfer.find("P010"), std::string::npos);
        EXPECT_EQ(result.targets.front().encoder, amd ? "hevc_amf" : "hevc_nvenc");
        EXPECT_EQ(result.targets.front().encoderLuid, policy.render.id);
        EXPECT_EQ(result.statistics.readbackBytes, 0u);
        EXPECT_EQ(result.statistics.renderedFrames, 6);
        EXPECT_NE(resources.snapshot().lastTransfer, Transfer::Host);
        auto media = media_source::createMediaSource();
        media_source::SourceConfig verify;
        verify.path = path;
        verify.audio = {48000, 2, ChannelLayout::Stereo};
        ASSERT_TRUE(media->open(verify));
        for (int i = 0; i < 6; ++i) {
            auto sample = media->videoFrame({i, {1, 24}});
            ASSERT_TRUE(sample) << sample.error;
            const auto& frame = *sample.value.frame;
            const auto& spec = frame.spec();
            ASSERT_EQ(spec.format, AV_PIX_FMT_YUV420P10LE);
            EXPECT_EQ(spec.bitDepth, 10);
            EXPECT_EQ(spec.colorTransfer, hlg ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_SMPTE2084);
            EXPECT_EQ(spec.colorPrimaries, AVCOL_PRI_BT2020);
            EXPECT_EQ(spec.colorSpace, AVCOL_SPC_BT2020_NCL);
            EXPECT_EQ(spec.colorRange, AVCOL_RANGE_MPEG);
            ASSERT_TRUE(frame.sourceColor());
            EXPECT_TRUE(frame.sourceColor()->dynamic.empty());
            EXPECT_EQ(frame.sourceColor()->mastering, MasteringDisplay{});
            auto* row =
                reinterpret_cast<const uint16_t*>(frame.get()->data[0] + 96 * frame.get()->linesize[0]);
            for (int x = 60; x < 320; x += 40) {
                EXPECT_GT(row[x], row[x - 40]) << name << " frame " << i;
            }
            EXPECT_GT(row[300], hlg ? 850 : 680);
            if (!i) {
                std::cout << "Hardware P010 " << name << " readback=" << result.statistics.readbackBytes
                          << " Y";
                for (int x = 20; x < 320; x += 40) {
                    std::cout << " " << row[x];
                }
                std::cout << std::endl;
            }
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST_P(Main10Delivery, DeniedFirstSharedSlotRejectsOrFallsBackBeforeOpeningTheMuxer) {
    const auto amd = GetParam();
    ResourceConfig policy;
    for (const auto& d : renderer::createGpuDeviceProvider()->enumerate(false)) {
        if (d.matched && !d.software && d.vendor == (amd ? 0x1002 : 0x10de)) {
            policy.render = policy.decode = {Policy::Require, d.id};
        }
    }
    if (!policy.render.id) {
        GTEST_SKIP() << "Needs a matching Vulkan and D3D11 adapter";
    }
    policy.host = false;
    // Bound the budget reported by the test without allocating that memory.
    policy.gpuLimit = 1ull << 30;
    ResourceSystem resources(policy, renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.start();
    HdrOutput files;
    for (bool allow : {false, true}) {
        const auto output = files.path / (allow ? "fallback.mp4" : "reject.mp4");
        ExportSessionConfig config;
        ASSERT_NO_FATAL_FAILURE(configureMain10(config, amd, amd, output.string()));
        config.output.targets.front().allowSoftwareFallback = allow;
        auto report = preflight(config);
        ASSERT_TRUE(report.ok()) << report.errors.front().reason;
        ASSERT_EQ(report.resolved.targets.size(), 1u);
        auto& target = report.resolved.targets.front();
        ASSERT_EQ(target.candidates.size(), allow ? 2u : 1u);
        ExportResult result;
        result.targets.push_back({output.string()});
        ExportProgressTracker tracker;
        OutputReservation reservation(config);
        StagedOutput staging(reservation, 0, result.warnings);
        ExportPipeline pipeline(config, [] { return false; });
        // Simulate the shared memory reservation failing after successful
        // P010 negotiation, without starving software's CPU frame pool.
        const Domain local{Kind::Local, policy.render.id};
        auto pressure = resources.reserve({{local, resources.snapshot().accounts.at(local).headroom()}});
        ASSERT_TRUE(pressure);
        auto prepare = [&] {
            return prepareFileConsumer(report.resolved, config.plan.settings, tracker, result, nullptr);
        };
        if (!allow) {
            EXPECT_THROW(prepare(), std::exception);
            EXPECT_FALSE(std::filesystem::exists(output));
            ASSERT_EQ(target.attempts.size(), 1u);
            EXPECT_NE(target.attempts[0].error.find("Shared texture device memory budget"), std::string::npos)
                << target.attempts[0].error;
            continue;
        }
        auto consumer = prepare();
        pressure.value.cancel();
        ASSERT_EQ(target.attempts.size(), 2u);
        EXPECT_NE(
            target.attempts.front().error.find("Shared texture device memory budget"), std::string::npos
        ) << target.attempts.front().error;
        EXPECT_EQ(target.encoder, "libx265");
        EXPECT_NE(target.transfer.find("YUV420P10LE"), std::string::npos);
        EXPECT_TRUE(std::ranges::any_of(result.warnings, [](const auto& m) {
            return m.find("Shared texture device memory budget") != std::string::npos;
        }));
        consumer->open(0, staging.handle());
        consumer->run(pipeline, [] {}, {});
        consumer->drain([] {});
        consumer->finish([] {});
        staging.commit();
        auto media = media_source::createMediaSource();
        media_source::SourceConfig source;
        source.path = output.string();
        source.audio = {48000, 2, ChannelLayout::Stereo};
        ASSERT_TRUE(media->open(source));
        for (int frame = 0; frame < 6; ++frame) {
            auto sample = media->videoFrame({frame, {1, 24}});
            ASSERT_TRUE(sample) << sample.error;
            const auto& spec = sample.value.frame->spec();
            EXPECT_EQ(spec.bitDepth, 10);
            EXPECT_EQ(spec.colorPrimaries, AVCOL_PRI_BT2020);
            EXPECT_EQ(spec.colorTransfer, amd ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_SMPTE2084);
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

INSTANTIATE_TEST_SUITE_P(Adapters, Main10Delivery, testing::Bool());

INSTANTIATE_TEST_SUITE_P(Adapters, ResourceInterop, testing::Bool());
} // namespace

namespace {
enum class Scenario { Normal, Elevated, CrossAdapter, Denied, Amd, AmdHevc, AmdMain10 };
class ResourceExport : public testing::TestWithParam<Scenario> {};
TEST_P(ResourceExport, PreviewAndExportShareOneGenerationAndDrain) {
    const bool elevated = GetParam() == Scenario::Elevated;
    const bool cross = GetParam() == Scenario::CrossAdapter;
    const bool main10 = GetParam() == Scenario::AmdMain10;
    const bool hevc = main10 || GetParam() == Scenario::AmdHevc;
    const bool amd = GetParam() == Scenario::Amd || hevc;
    ResourceConfig policy;
    if (amd) {
        for (const auto& d : heisenberg::renderer::createGpuDeviceProvider()->enumerate(false))
            if (d.matched && !d.software && d.vendor == 0x1002)
                policy.render = policy.decode = {Policy::Require, d.id};
        if (!policy.render.id) GTEST_SKIP() << "Requires AMD Vulkan and D3D11";
        policy.host = false;
    }
    if (GetParam() == Scenario::Denied) policy.encodeSlots = 0;
    if (cross) {
        for (auto& d : heisenberg::renderer::createGpuDeviceProvider()->enumerate(false)) {
            if (!d.matched || d.software) continue;
            if (!d.discrete) policy.decode = {Policy::Require, d.id};
            if (d.discrete && d.vendor == 0x10de) policy.render = {Policy::Require, d.id};
        }
        if (!policy.decode.id || !policy.render.id) GTEST_SKIP() << "Requires integrated GPU and NVIDIA GPU";
    }
    ResourceSystem resources(policy, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    resources.sample();
    auto list = resources.start();
    auto admission = resources.reserve({{Domain{}, elevated ? resources.config().cpuLimit * 81 / 100 : 0}});
    ASSERT_TRUE(admission);
    resources.sample();
    if (elevated) ASSERT_FALSE(resources.allowPrefetch());
    if (std::ranges::none_of(list.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    struct Output {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("heisenberg-resource-" + std::to_string(Clock::now().time_since_epoch().count()) + ".mp4");
        ~Output() {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } output;
    {
        Timeline timeline;
        timeline.id = "shared";
        timeline.width = 320;
        timeline.height = 180;
        timeline.fps = 24;
        Track track;
        track.id = "video";
        Clip clip;
        clip.id = "clip";
        clip.mediaRef = "source";
        clip.durationFrames = 48;
        track.clips.push_back(clip);
        timeline.tracks.push_back(track);
        MediaManifest manifest;
        MediaManifestEntry entry;
        entry.id = "source";
        entry.duration = 2;
        entry.source.path = HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
        entry.hasAudio = true;
        ASSERT_TRUE(manifest.add(entry));
        auto color = main10 ? newProjectColorSettings() : ColorSettings{};
        color.inputColorSpaces["source"] = "Rec.1886 Rec.709 - Display";
        ExportSessionConfig config;
        std::string error;
        ASSERT_TRUE(CompositionBuilder::build(timeline, manifest, "", color, config.plan, &error)) << error;
        auto& target = config.output.targets.emplace_back();
        target.outputPath = output.path.string();
        target.gop = 24;
        target.threads = 1;
        if (cross || amd) {
            config.output.hardwareDecode = true;
            config.output.allowDecodeFallback = false;
            if (hevc) target.videoCodec = ExportVideoCodec::H265;
            if (main10) {
                target.delivery.standard = VideoStandard::Pq;
                target.bitDepth = 10;
            }
            target.backend = amd ? EncoderBackend::AMF : EncoderBackend::NVENC;
            target.allowSoftwareFallback = false;
            target.adapterLuid = policy.render.id;
            target.bitRate = 1500000;
            target.width = 640;
            target.height = 480;
            target.bFrames = 0;
        } else {
            target.crf = 18;
        }
        RenderEngine preview;
        ASSERT_TRUE(preview.initialize(&error)) << error;
        auto key = resources.snapshot().vulkan;
        ExportSession session(std::move(config));
        auto start = session.start().get();
        if (GetParam() == Scenario::Denied) {
            EXPECT_NE(start.status, ExportStartStatus::Ready);
            session.wait();
            EXPECT_NE(start.error.find("Encoder input budget exhausted"), std::string::npos) << start.error;
            EXPECT_FALSE(std::filesystem::exists(output.path));
            EXPECT_EQ(resources.snapshot().accounts[{Kind::EncodeSlots}].pending, 0);
            return;
        }
        ASSERT_EQ(start.status, ExportStartStatus::Ready) << start.error;
        if (amd) {
            ASSERT_EQ(start.resolved.targets.front().transfer, main10 ?
                "Vulkan P010 -> NT shared AMF Vulkan surface" : "Vulkan NV12 -> NT shared AMF Vulkan surface");
        }
        for (int i = 0; i < 12; ++i) {
            RenderRequest request;
            request.blank = true;
            request.targetFrame = i;
            request.settings = TimelineSettings::fromTimelineSettings(320, 180, 24);
            auto frame = preview.render(request, &error);
            ASSERT_TRUE(frame) << error;
            ASSERT_TRUE(preview.download(frame, DownloadFormat::RgbaFloat, &error)) << error;
            EXPECT_EQ(resources.snapshot().vulkan, key);
        }
        preview.shutdown();
        session.wait();
        auto result = session.result();
        ASSERT_TRUE(result.succeeded()) << result.error;
        EXPECT_EQ(result.statistics.renderedFrames, 48);
        if (elevated) EXPECT_EQ(result.statistics.peakFrames, 1);
        EXPECT_GT(std::filesystem::file_size(output.path), 0);
        if (cross || amd) {
            EXPECT_EQ(result.statistics.readbackBytes, 0u);
            ASSERT_EQ(result.targets.size(), 1);
            EXPECT_EQ(result.targets.front().encoderLuid, policy.render.id);
            EXPECT_EQ(result.targets.front().encoder, hevc ? "hevc_amf" : amd ? "h264_amf" : "h264_nvenc");
            auto state = resources.snapshot();
            EXPECT_EQ(state.vulkan.id, policy.render.id);
            EXPECT_EQ(state.lastInput.id, policy.decode.id);
            if (cross) EXPECT_EQ(state.lastTransfer, Transfer::Host);
            else EXPECT_NE(state.lastTransfer, Transfer::Host);
            media_source::SourceConfig verify;
            verify.path = output.path.string();
            verify.audio = {48000, 2, ChannelLayout::Stereo};
            auto source = media_source::createMediaSource();
            ASSERT_TRUE(source->open(verify));
            for (int i = 0; i < 48; ++i) {
                auto sample = source->videoFrame({i, {1, 24}});
                ASSERT_TRUE(sample) << i;
                if (!amd) continue;
                const auto* decoded = sample.value.frame->get();
                ASSERT_TRUE(decoded && decoded->data[0] && !decoded->hw_frames_ctx);
                if (main10) {
                    ASSERT_EQ(decoded->format,AV_PIX_FMT_YUV420P10LE);
                    EXPECT_EQ(decoded->color_trc,AVCOL_TRC_SMPTE2084);
                    EXPECT_EQ(decoded->color_primaries,AVCOL_PRI_BT2020);
                    EXPECT_EQ(decoded->colorspace,AVCOL_SPC_BT2020_NCL);
                    EXPECT_EQ(decoded->color_range,AVCOL_RANGE_MPEG);
                }
                int low = 1023, high = 0;
                for (int y = 0; y < decoded->height; y += 8) {
                    auto* row = decoded->data[0] + y * decoded->linesize[0];
                    for (int x = 0; x < decoded->width; x += 8) {
                        const int value = main10 ? reinterpret_cast<uint16_t*>(row)[x] : row[x];
                        low = std::min(low,value);
                        high = std::max(high,value);
                    }
                }
                EXPECT_GT(high - low, 32) << "Blank AMF frame " << i;
            }
        }
    }
    admission.value.cancel();
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
    for (auto& [domain, account] : resources.snapshot().accounts) {
        EXPECT_EQ(account.pending, 0);
        EXPECT_EQ(account.tracked, 0);
    }
}
INSTANTIATE_TEST_SUITE_P(Policy, ResourceExport,
                         testing::Values(Scenario::Normal, Scenario::Elevated, Scenario::CrossAdapter, Scenario::Denied,
                                         Scenario::Amd, Scenario::AmdHevc, Scenario::AmdMain10));
} // namespace

#include <windows.h>
namespace {
TEST(OutputSystemTest, EnumeratesEndpointsWithoutStartingPlayback) {
    auto audio = output::OutputSystem::createAudioOutput();
    EXPECT_FALSE(audio->isPlaying());
    EXPECT_FALSE(audio->initialize({}, [](float*, uint32_t) {}));
    for (const auto& display : output::OutputSystem::displays()) {
        EXPECT_FALSE(display.name.empty());
        EXPECT_GT(display.width, 0);
        EXPECT_GT(display.height, 0);
    }
    auto devices = output::OutputSystem::audioDevices();
    for (const auto& device : devices) EXPECT_TRUE(device.endpoint);
    const auto primary = std::ranges::find_if(devices, [](const auto& device) { return device.isDefault; });
    if (primary != devices.end()) {
        EXPECT_TRUE(audio->initialize({48000, 2, ChannelLayout::Stereo},
                                      [](float*, uint32_t) {}, primary->endpoint));
        devices.clear();
        EXPECT_FALSE(audio->isPlaying());
    }
}

TEST(OutputSystemTest, RebindsWithoutRestartingRenderer) {
    ResourceSystem resources({}, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    auto devices = resources.start();
    if (std::ranges::none_of(devices.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    {
        struct Window {
            HWND handle = CreateWindowExW(0, L"STATIC", L"Output test", WS_OVERLAPPEDWINDOW,
                                          0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            ~Window() { if (handle) DestroyWindow(handle); }
        } window;
        ASSERT_TRUE(window.handle);
        RenderEngine engine;
        std::string error;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        const auto key = engine.deviceKey();
        auto video = output::OutputSystem::createVideoOutput();
        auto stale = key;
        ++stale.generation;
        EXPECT_FALSE(video->attachSurface(window.handle, 320, 240, stale, &error));
        EXPECT_FALSE(video->hasSurface());
        RenderRequest request;
        request.blank = true;
        request.settings = TimelineSettings::fromTimelineSettings(320, 240, 24);
        for (int i = 0; i < 2; ++i) {
            request.targetFrame = i;
            auto frame = engine.renderOutput(request, {"sRGB - Display", "Un-tone-mapped", {}}, &error);
            ASSERT_TRUE(frame) << error;
            ASSERT_TRUE(video->attachSurface(window.handle, 320, 240, key, &error)) << error;
            video->resize(320, 240);
            EXPECT_TRUE(video->present(frame));
            video->detachSurface();
            EXPECT_FALSE(video->present(frame));
            EXPECT_EQ(engine.deviceKey(), key);
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST(OutputSystemTest, MonitorChangesReusePausedFrameAndPreserveDelivery) {
    ResourceSystem resources({}, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    auto devices = resources.start();
    if (std::ranges::none_of(devices.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    {
        struct Window {
            HWND handle = CreateWindowExW(0, L"STATIC", L"Monitor test", WS_POPUP,
                                          0, 0, 320, 192, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            ~Window() { if (handle) DestroyWindow(handle); }
        } window;
        ASSERT_TRUE(window.handle);
        RenderEngine engine;
        std::string error;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        auto video = output::OutputSystem::createVideoOutput();
        ASSERT_TRUE(video->attachSurface(window.handle, 320, 192, engine.deviceKey(), &error)) << error;
        media_source::SourceConfig input;
        input.path = RESOURCE_P010;
        input.audio = {48000, 2, ChannelLayout::Stereo};
        auto media = media_source::createMediaSource();
        ASSERT_TRUE(media->open(input));
        auto sample = media->videoFrame({0,{1,24}}, media_source::Context{1});
        ASSERT_TRUE(sample);
        RenderRequest request;
        request.source = sample.value.frame;
        request.sourceMode = true;
        request.settings = TimelineSettings::fromTimelineSettings(320,192,24);
        auto settings = newProjectColorSettings();
        settings.video.mode = ProjectMode::Hdr;
        auto frame = engine.renderOutput(request, color::videoOutput(settings,true), &error);
        ASSERT_TRUE(frame) << error;
        const auto position = frame.position();
        PlaceboConverter converter;
        auto before = VideoEncoder::reserveInput(320,192,false,VideoStandard::Pq);
        converter.download(frame,*before);
        using output::MonitorMode;
        for (auto mode : {MonitorMode::Auto,MonitorMode::Sdr,MonitorMode::Hdr,MonitorMode::Auto}) {
            video->refreshMonitor(mode);
            ASSERT_TRUE(video->present(frame)) << video->monitorStatus();
            EXPECT_EQ(frame.position(),position);
            const auto status = video->monitorStatus();
            std::cout << "Monitor path " << status << std::endl;
            if (mode == MonitorMode::Sdr || !output::displayState(window.handle).active)
                EXPECT_TRUE(status.starts_with("SDR")) << status;
            else EXPECT_TRUE(status.starts_with("HDR") || status.starts_with("SDR (")) << status;
            EXPECT_FALSE(video->refreshMonitor(mode));
        }
        auto after = VideoEncoder::reserveInput(320,192,false,VideoStandard::Pq);
        converter.download(frame,*after);
        for (int p=0;p<3;++p) for(int y=0;y<(p?96:192);++y)
            ASSERT_EQ(std::memcmp(before->data[p]+y*before->linesize[p],
                                  after->data[p]+y*after->linesize[p], p?320:640),0);
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST(OutputSystemTest, PresentReturnsTheOnlyRenderSlotBeforeTheNextFrame) {
    ResourceConfig config;
    config.renderSlots = 1;
    ResourceSystem resources(config, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    auto devices = resources.start();
    if (std::ranges::none_of(devices.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    {
        struct Window {
            HWND handle = CreateWindowExW(0, L"STATIC", L"Single render slot", WS_POPUP,
                                          0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            ~Window() { if (handle) DestroyWindow(handle); }
        } window;
        ASSERT_TRUE(window.handle);
        RenderEngine engine;
        std::string error;
        ASSERT_TRUE(engine.initialize(&error)) << error;
        auto video = output::OutputSystem::createVideoOutput();
        ASSERT_TRUE(video->attachSurface(window.handle, 320, 240, engine.deviceKey(), &error)) << error;
        RenderRequest request;
        request.blank = true;
        request.settings = TimelineSettings::fromTimelineSettings(320, 240, 24);
        for (int i = 0; i < 8; ++i) {
            request.targetFrame = i;
            auto frame = engine.renderOutput(request, {"sRGB - Display", "Un-tone-mapped", {}}, &error);
            ASSERT_TRUE(frame) << error;
            ASSERT_TRUE(video->present(frame));
            frame = {};
            EXPECT_EQ(resources.snapshot().accounts.at({Kind::RenderSlots}).tracked, 0u);
        }
    }
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST(ResourcePreview, ManagedHdrMonitorAndResolutionRetainThePausedFrame) {
    ResourceSystem resources({}, createGpuDeviceProvider());
    ApplicationResources binding(resources);
    auto devices = resources.start();
    if (std::ranges::none_of(devices.items, [](auto& d) { return d.vulkan && !d.software; })) {
        GTEST_SKIP() << "No hardware Vulkan adapter";
    }

    struct Window {
        HWND handle = CreateWindowExW(
            0,
            L"STATIC",
            L"HDR monitor",
            WS_OVERLAPPEDWINDOW,
            0,
            0,
            320,
            240,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr
        );

        ~Window() {
            if (handle) {
                DestroyWindow(handle);
            }
        }
    } window;

    ASSERT_TRUE(window.handle);

    struct Listener final : IPreviewer::Listener {
        std::atomic<unsigned> frames{};
        std::atomic<double> position{-1};
        std::mutex mutex;
        std::string status, error;

        void onFramePresented(double t) override {
            position = t;
            ++frames;
        }

        void onMonitorChanged(const std::string& message) override {
            std::lock_guard lock(mutex);
            status = message;
        }

        void onOpenFailed(const std::string& message) override {
            std::lock_guard lock(mutex);
            error = message;
        }

        void onRenderFailed(const std::string& message) override {
            onOpenFailed(message);
        }

        std::string monitor() {
            std::lock_guard lock(mutex);
            return status;
        }

        std::string failure() {
            std::lock_guard lock(mutex);
            return error;
        }
    } listener;

    auto preview = IPreviewer::create();
    preview->setListener(&listener);
    preview->setHardwareDecode(false);
    preview->attachWindow(window.handle, 320, 240);
    auto settings = newProjectColorSettings();
    settings.video.mode = ProjectMode::Hdr;
    auto waitFor = [&](auto predicate) {
        auto end = Clock::now() + std::chrono::seconds(6);
        while (!predicate() && Clock::now() < end && listener.failure().empty()) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                DispatchMessageW(&msg);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return predicate() && listener.failure().empty();
    };
    preview->openSource(PQ_MOTION, settings, "hdr-motion");
    ASSERT_TRUE(waitFor([&] { return listener.frames > 0; })) << listener.failure();
    ASSERT_FALSE(preview->isPlaying());
    preview->seek(3.0 / 24);
    ASSERT_TRUE(waitFor([&] { return std::abs(listener.position - 3.0 / 24) < 1e-5; })) << listener.position;
    const auto paused = preview->currentTime();
    const auto countBefore = listener.frames.load();
    settings.video.inputs["hdr-motion"].exposureStops = -0.5;
    preview->updateSourceColorSettings(settings);
    ASSERT_TRUE(waitFor([&] { return listener.frames > countBefore; })) << listener.failure();
    EXPECT_DOUBLE_EQ(preview->currentTime(), paused);
    EXPECT_NEAR(listener.position.load(), 3.0 / 24, 1e-5);
    const auto screen = output::displayState(window.handle);
    for (auto mode : {output::MonitorMode::Sdr, output::MonitorMode::Hdr, output::MonitorMode::Auto}) {
        preview->refreshMonitor(mode);
        preview->resize(320, 192);
        // Synchronize with the native swap and redraw on the render thread.
        preview->effectGraphSnapshot();
        const auto actual = listener.monitor();
        std::cout << "Managed monitor " << int(mode) << ": " << actual << " at " << paused << "s\n";
        if (mode == output::MonitorMode::Sdr || !screen.active) {
            EXPECT_TRUE(actual.starts_with("SDR")) << actual;
        } else {
            EXPECT_TRUE(actual.starts_with("HDR ") || actual.starts_with("SDR (")) << actual;
        }
        if (mode == output::MonitorMode::Hdr && !screen.active) {
            EXPECT_TRUE(actual.starts_with("SDR (")) << actual;
        }
        for (unsigned divisor : {2u, 4u, 1u}) {
            const auto count = listener.frames.load();
            preview->setPreviewDivisor(divisor);
            ASSERT_TRUE(waitFor([&] { return listener.frames > count; })) << listener.failure();
            EXPECT_DOUBLE_EQ(preview->currentTime(), paused);
            EXPECT_NEAR(listener.position.load(), 3.0 / 24, 1e-5);
            EXPECT_FALSE(preview->isPlaying());
        }
    }
    preview->openSource(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD, settings, "sdr");
    ASSERT_TRUE(waitFor([&] { return preview->duration() > 5 && listener.position == 0; }))
        << listener.failure();
    preview->play();
    ASSERT_TRUE(waitFor([&] { return preview->isPlaying() && listener.position > 0; }));
    const auto before = listener.position.load();
    preview->refreshMonitor(output::MonitorMode::Sdr);
    preview->setPreviewDivisor(2);
    ASSERT_TRUE(waitFor([&] { return listener.position > before + 0.12; })) << listener.failure();
    preview->pause();
    ASSERT_TRUE(waitFor([&] { return !preview->isPlaying(); }));
    preview->refreshMonitor(output::MonitorMode::Auto);
    preview->effectGraphSnapshot();
    EXPECT_TRUE(listener.failure().empty()) << listener.failure();
    preview->detachWindow();
    preview->shutdown();
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}

TEST(ResourceRecovery, ReattachesPausedPreviewAndIgnoresLateLoss) {
    ResourceSystem resources({}, heisenberg::renderer::createGpuDeviceProvider());
    ApplicationResources binding(resources);
    auto devices = resources.start();
    if (std::ranges::none_of(devices.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    struct Window {
        HWND handle = CreateWindowExW(0, L"STATIC", L"Preview recovery", WS_OVERLAPPEDWINDOW,
                                      0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Window() { if (handle) DestroyWindow(handle); }
    } window;
    ASSERT_TRUE(window.handle);
    struct Listener : IPreviewer::Listener {
        std::atomic<unsigned> frames{};
        void onFramePresented(double) override { ++frames; }
    } listener;
    auto preview = IPreviewer::create();
    preview->setListener(&listener);
    preview->setHardwareDecode(false);
    preview->attachWindow(window.handle, 320, 240);
    preview->open(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD);
    auto waitFor = [&](unsigned n) {
        auto end = Clock::now() + std::chrono::seconds(6);
        while (listener.frames < n && Clock::now() < end) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return listener.frames >= n;
    };
    ASSERT_TRUE(waitFor(1));
    const auto key = resources.snapshot().vulkan;
    ASSERT_NE(key.generation, 0);
    const auto next = listener.frames.load() + 1;
    ASSERT_TRUE(resources.reportFailure(key, -4, "injected after presentation"));
    ASSERT_TRUE(waitFor(next));
    EXPECT_GT(resources.snapshot().vulkan.generation, key.generation);
    EXPECT_FALSE(resources.reportFailure(key, -4, "late"));
    // Simulate another consumer retaining the previous device during loss.
    auto held = resources.videoDevice(Api::Vulkan);
    ASSERT_TRUE(held);
    auto second = held.value.key();
    const auto finalFrame = listener.frames.load() + 1;
    ASSERT_TRUE(resources.reportFailure(second, -4, "held by another session"));
    preview->effectGraphSnapshot(); // synchronize with render-thread teardown
    held.value = {};
    resources.sample();
    ASSERT_TRUE(waitFor(finalFrame));
    EXPECT_GT(resources.snapshot().vulkan.generation, second.generation);
    preview->detachWindow();
    preview->shutdown();
    EXPECT_TRUE(resources.shutdown(Clock::now() + std::chrono::seconds(2)).empty());
}
} // namespace
