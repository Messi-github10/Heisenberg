#include <Resources/Runtime/GpuRuntime.hpp>
#include <Preview/IPreviewer.hpp>
#include <Output/OutputSystem.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <Export/ExportSession.hpp>
#include <filesystem>
#include <future>
#include <Resources/ResourceSystem.hpp>
#include <Media/MediaSource/MediaSourceFactory.hpp>
#include <RenderEngine/RenderEngine.hpp>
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
INSTANTIATE_TEST_SUITE_P(Adapters, ResourceInterop, testing::Bool());
} // namespace

namespace {
enum class Scenario { Normal, Elevated, CrossAdapter, Denied, Amd, AmdHevc };
class ResourceExport : public testing::TestWithParam<Scenario> {};
TEST_P(ResourceExport, PreviewAndExportShareOneGenerationAndDrain) {
    const bool elevated = GetParam() == Scenario::Elevated;
    const bool cross = GetParam() == Scenario::CrossAdapter;
    const bool hevc = GetParam() == Scenario::AmdHevc;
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
        ColorSettings color;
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
            ASSERT_EQ(start.resolved.targets.front().transfer, "Vulkan NV12 -> NT shared AMF Vulkan surface");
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
                int low = 255, high = 0;
                for (int y = 0; y < decoded->height; y += 8) {
                    auto* row = decoded->data[0] + y * decoded->linesize[0];
                    for (int x = 0; x < decoded->width; x += 8) {
                        low = std::min(low, int(row[x]));
                        high = std::max(high, int(row[x]));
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
                                         Scenario::Amd, Scenario::AmdHevc));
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
