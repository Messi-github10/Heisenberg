#include <volk.h>
#include <Output/Video/SwapChain.hpp>
#include <Output/Video/VideoPresenter.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <RenderEngine/Interop/FrameAccess.hpp>
#include <RenderEngine/RenderEngine.hpp>
#include <RenderEngine/VideoNormalizer.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>
extern "C" {
#include <libavutil/frame.h>
}

namespace {
using namespace heisenberg;
using namespace heisenberg::renderer;
using Clock = std::chrono::steady_clock;

TEST(PlaceboRenderConfigTest, PreservesPassDefaultsAndIsolatesChanges) {
    auto unpack = placeboRenderParams(PlaceboPass::Unpack);
    EXPECT_TRUE(unpack.disable_linear_scaling);
    EXPECT_EQ(unpack.background, PL_CLEAR_SKIP);
    EXPECT_EQ(unpack.border, PL_CLEAR_COLOR);
    EXPECT_FLOAT_EQ(unpack.background_transparency, 1.0f);
    unpack.background_transparency = 0.0f;
    EXPECT_FLOAT_EQ(placeboRenderParams(PlaceboPass::Unpack).background_transparency, 1.0f);

    const auto normalize = placeboRenderParams(PlaceboPass::Normalize);
    EXPECT_EQ(normalize.background, PL_CLEAR_SKIP);
    EXPECT_EQ(normalize.border, PL_CLEAR_SKIP);
    EXPECT_EQ(normalize.disable_linear_scaling, pl_render_default_params.disable_linear_scaling);
    EXPECT_FLOAT_EQ(normalize.background_transparency, 0.0f);
    for (auto pass : {PlaceboPass::Present, PlaceboPass::Export}) {
        const auto params = placeboRenderParams(pass);
        EXPECT_TRUE(params.disable_linear_scaling);
        EXPECT_EQ(params.border, pl_render_default_params.border);
        EXPECT_EQ(params.background, pl_render_default_params.background);
        EXPECT_EQ(params.upscaler, pl_render_default_params.upscaler);
        EXPECT_EQ(params.downscaler, pl_render_default_params.downscaler);
        EXPECT_EQ(params.deband_params, pl_render_default_params.deband_params);
        EXPECT_EQ(params.dither_params, pl_render_default_params.dither_params);
    }
}

TEST(PlaceboNormalizeTest, AlternatingSoftwareFramesKeepRangeSpecificBlackBars) {
    std::array<std::shared_ptr<AVFrame>, 2> sources;
    for (int i = 0; i < 2; ++i) {
        sources[i].reset(av_frame_alloc(), [](AVFrame* frame) { av_frame_free(&frame); });
        ASSERT_TRUE(sources[i]);
        auto& source = *sources[i];
        source.width = 320;
        source.height = 320;
        source.format = AV_PIX_FMT_RGBA;
        source.color_range = AVCOL_RANGE_JPEG;
        source.colorspace = AVCOL_SPC_RGB;
        source.color_trc = AVCOL_TRC_BT709;
        source.color_primaries = AVCOL_PRI_BT709;
        ASSERT_GE(av_frame_get_buffer(&source, 32), 0);
        for (int y = 0; y < source.height; ++y) {
            auto* row = source.data[0] + y * source.linesize[0];
            for (int x = 0; x < source.width; ++x) {
                row[4 * x] = row[4 * x + 1] = row[4 * x + 2] = i ? 255 : 0;
                row[4 * x + 3] = 255;
            }
        }
    }

    for (auto range : {ColorRange::Full, ColorRange::Limited}) {
        auto settings = TimelineSettings::fromTimelineSettings(640, 360, 24);
        settings.setWorkingFormat(WorkingFormat::Rgba8);
        settings.setRange(range);
        VideoNormalizer normalizer;
        std::string error;
        ASSERT_TRUE(normalizer.initialize(settings, &error)) << error;
        constexpr int frames = 64;
        double elapsed = 0;
        for (int i = -8; i < frames; ++i) {
            const int index = (i + 8) % 2;
            const auto start = Clock::now();
            auto result = normalizer.normalize(sources[index].get(), &error);
            if (i >= 0) {
                elapsed += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
            }
            ASSERT_TRUE(result) << error;
            ASSERT_EQ(result->format, AV_PIX_FMT_RGBA);
            const int black = range == ColorRange::Full ? 0 : 16;
            const int white = range == ColorRange::Full ? 255 : 235;
            const auto* row = result->data[0] + (result->height / 2) * result->linesize[0];
            for (int c = 0; c < 3; ++c) {
                EXPECT_EQ(row[c], black);
                EXPECT_NEAR(row[4 * (result->width / 2) + c], index ? white : black, 1);
            }
            EXPECT_EQ(row[3], 255);
        }
        std::cout << "[placebo normalize] range=" << toString(range) << " frames=" << frames
                  << " mean_us=" << elapsed / frames << '\n';
    }
}

class PlaceboPipelineTest : public testing::Test {
  protected:
    RenderEngine engine;
    std::string error;
    uint64_t errors{};
    static constexpr int width = 1920, height = 1080, warmup = 8, frames = 64;

    void SetUp() override {
        errors = VulkanContext::instance().validationErrorCount();
        ASSERT_TRUE(engine.initialize(&error)) << error;
    }

    RenderedFrame outputFrame(int index) {
        RenderRequest request;
        request.blank = true;
        request.targetFrame = index;
        request.settings = TimelineSettings::fromTimelineSettings(width, height, 24);
        return engine.renderOutput(request, {"sRGB - Display", "Un-tone-mapped", {}}, &error);
    }

    void TearDown() override {
        engine.shutdown();
        EXPECT_EQ(VulkanContext::instance().validationErrorCount(), errors);
    }
};

TEST_F(PlaceboPipelineTest, PresentRepeatedAndTransientFrames) {
    struct Window {
        HWND handle = CreateWindowExW(
            0,
            L"STATIC",
            L"Presentation test",
            WS_POPUP,
            0,
            0,
            width,
            height,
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
    auto lease = resource::applicationResources().videoDevice(resource::Api::Vulkan);
    ASSERT_TRUE(lease);
    auto context = resource::borrowPlaceboGpu(lease.value);
    auto vk = context->plVulkan();
    PlaceboRenderer blitter(context->plGpu());
    auto chain = std::make_unique<output::SwapChain>();
    ASSERT_TRUE(chain->initialize(vk, vk->instance, window.handle, width, height));
    output::VideoPresenter presenter;
    ASSERT_TRUE(presenter.initialize(context->plGpu(), vk, std::move(chain), width, height));

    std::array<RenderedFrame, 4> inputs;
    for (int i = 0; i < inputs.size(); ++i) {
        inputs[i] = outputFrame(i);
        ASSERT_TRUE(inputs[i]) << error;
    }
    // Opt-in long samples keep the ordinary regression test short. Exclude
    // the playback scheduler's own delay from presentFrame's wall time.
    const auto* value = std::getenv("HEISENBERG_TEST_PLACEBO_TIMING");
    const std::string_view mode = value ? value : "";
    const bool paced = mode == "24fps";
    const int preRoll = mode == "sustained" ? 24 : warmup;
    const int count = paced ? 120 : mode == "sustained" ? 512 : frames;
    const auto anchor = Clock::now();
    const auto pace = [&](int i) {
        if (paced) {
            std::this_thread::sleep_until(anchor + std::chrono::microseconds(i * 1'000'000LL / 24));
        }
    };
    for (int i = 0; i < preRoll; ++i) {
        pace(i);
        ASSERT_TRUE(presenter.presentFrame(inputs[0], blitter));
        if (i < output::SwapChain::depth) {
            // Even a paused image can be presented again without blocking
            // on the previous read while another slot is available.
            EXPECT_EQ(presenter.syncStats().timelineWaits, 0u);
        }
    }
    const auto before = presenter.syncStats();
    double us = 0;
    for (int i = 0; i < count; ++i) {
        pace(i + preRoll);
        const auto start = Clock::now();
        ASSERT_TRUE(presenter.presentFrame(inputs[i % inputs.size()], blitter));
        us += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }
    const auto after = presenter.syncStats();
    EXPECT_EQ(after.fullDrains, 0u);
    EXPECT_GT(after.peakPending, 0u);
    EXPECT_LE(after.peakPending, output::SwapChain::depth);
    std::cout << "[placebo present] frames=" << count << " mean_us=" << us / count
              << " full_drains=" << after.fullDrains - before.fullDrains
              << " timeline_waits=" << after.timelineWaits - before.timelineWaits << " mean_explicit_wait_us="
              << (after.waitNanoseconds - before.waitNanoseconds) / (1000.0 * count) << " mean_acquire_us="
              << (after.acquireNanoseconds - before.acquireNanoseconds) / (1000.0 * count)
              << " mean_submit_swap_us="
              << (after.submitAndSwapNanoseconds - before.submitAndSwapNanoseconds) / (1000.0 * count)
              << " peak_pending=" << after.peakPending << '\n';

    presenter.resize(0, 0);
    EXPECT_FALSE(presenter.presentFrame(inputs[0], blitter));
    presenter.resize(width, height);
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(presenter.presentFrame(outputFrame(i), blitter)) << error;
    }
    // Reuse the last presented image on another libplacebo context without
    // detaching the surface or explicitly draining the presentation queue.
    ASSERT_TRUE(presenter.presentFrame(inputs[0], blitter));
    PlaceboConverter converter;
    std::shared_ptr<AVFrame> planeFrame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    ASSERT_TRUE(planeFrame);
    planeFrame->format = AV_PIX_FMT_NV12;
    planeFrame->width = 320;
    planeFrame->height = 192;
    ASSERT_GE(av_frame_get_buffer(planeFrame.get(), 32), 0);
    converter.download(inputs[0], *planeFrame);
    EXPECT_NEAR(planeFrame->data[0][0], 16, 1);
    EXPECT_TRUE(presenter.presentFrame(inputs[0], blitter));
    presenter.shutdown();
    EXPECT_TRUE(engine.download(inputs[0], DownloadFormat::RgbaFloat, &error)) << error;
}

TEST_F(PlaceboPipelineTest, Nv12PlaneHandoff) {
    auto input = outputFrame(0);
    ASSERT_TRUE(input) << error;
    PlaceboConverter converter;
    const auto device = FrameAccess::deviceContext(input).device;
    EXPECT_THROW(
        converter.nv12(
            input, width, height,
            [](const auto&, const auto&, const auto&) { throw std::runtime_error("consumer cancelled"); }
        ),
        std::runtime_error
    );
    double totalUs = 0.0, submitUs = 0.0;
    for (int i = -warmup; i < frames; ++i) {
        const auto start = Clock::now();
        converter.nv12(input, width, height, [&](const auto& y, const auto& uv, const auto& returned) {
            if (i >= 0) {
                submitUs += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
            }
            const VkSemaphore handles[] = {y.ready.semaphore, uv.ready.semaphore, returned.semaphore};
            const uint64_t values[] = {y.ready.value, uv.ready.value, returned.value};
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 3;
            wait.pSemaphores = handles;
            wait.pValues = values;
            ASSERT_EQ(vkWaitSemaphores(device, &wait, 5'000'000'000ull), VK_SUCCESS);
        });
        if (i >= 0) {
            totalUs += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        }
    }
    std::cout << "[placebo nv12] frames=" << frames << " mean_to_callback_us=" << submitUs / frames
              << " mean_including_wait_us=" << totalUs / frames << '\n';
}

TEST_F(PlaceboPipelineTest, HostDownloadReturnsSourceAfterErrorsAndFormatChanges) {
    auto input = outputFrame(0);
    ASSERT_TRUE(input) << error;
    PlaceboConverter converter;
    for (auto format : {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12}) {
        std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
        ASSERT_TRUE(frame);
        frame->format = format;
        frame->width = 320;
        frame->height = 192;
        EXPECT_THROW(converter.download(input, *frame), std::runtime_error);
        ASSERT_GE(av_frame_get_buffer(frame.get(), 32), 0);
        converter.download(input, *frame);
        EXPECT_NEAR(frame->data[0][0], 16, 1);
        EXPECT_NEAR(frame->data[1][0], 128, 1);
        EXPECT_NEAR(format == AV_PIX_FMT_NV12 ? frame->data[1][1] : frame->data[2][0], 128, 1);
    }
    EXPECT_TRUE(engine.download(input, DownloadFormat::RgbaFloat, &error)) << error;
}
} // namespace
