#include <volk.h>
#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>
#include <RenderEngine/RenderEngine.hpp>
#include <Media/Encoder/VideoEncoder.hpp>
#include <Output/Video/VideoPresenter.hpp>
#include <Output/Video/Monitor.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <numbers>
#include <algorithm>
#include <vector>

namespace {
using namespace heisenberg::renderer;
using heisenberg::output::blitPresentationFrame;

// Analytic IEC sRGB function, independent of OCIO/libplacebo CPU helpers.
float encodeSrgb(float linear) {
    return linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

class VideoPresenterPixelTest : public testing::Test {
protected:
    std::unique_ptr<PlaceboGpuContext> imported;
    std::unique_ptr<PlaceboRenderer> blitter;
    pl_gpu gpu = nullptr;
    std::vector<pl_tex> textures;
    uint64_t validationBaseline = 0;
    void SetUp() override {
        auto& shared = VulkanContext::instance();
        shared.initLoader();
        shared.createInstance();
        shared.createDevice();
        validationBaseline = shared.validationErrorCount();
        VulkanResources resources;
        resources.instance = shared.vkInstance();
        resources.physDevice = shared.physicalDevice();
        resources.device = shared.device();
        resources.graphicsQF = shared.graphicsQueueFamily();
        resources.graphicsQueue = shared.graphicsQueue();
        resources.getProcAddr = shared.getInstanceProcAddr();
        resources.enabledFeatures = shared.enabledDeviceFeatures();
        resources.enabledExtensions = shared.enabledDeviceExtensions();
        imported = std::make_unique<PlaceboGpuContext>(resources);
        gpu = imported->plGpu();
        blitter = std::make_unique<PlaceboRenderer>(gpu);
    }
    void TearDown() override {
        if (gpu) {
            pl_gpu_finish(gpu);
            blitter.reset();
            for (auto texture : textures) pl_tex_destroy(gpu, &texture);
            imported.reset();
        }
        auto& shared = VulkanContext::instance();
        EXPECT_EQ(shared.validationErrorCount(), validationBaseline);
        EXPECT_EQ(volkGetLoadedInstance(), static_cast<VkInstance>(shared.vkInstance()));
        EXPECT_EQ(volkGetLoadedDevice(), static_cast<VkDevice>(shared.device()));
        EXPECT_NO_THROW(shared.createDevice());
    }
    pl_tex source(const std::vector<float>& pixels, int width, int height) {
        pl_tex_params params{};
        params.w = width; params.h = height;
        params.format = pl_find_fmt(gpu, PL_FMT_FLOAT, 4, 32, 32, PL_FMT_CAP_SAMPLEABLE);
        params.sampleable = true; params.initial_data = pixels.data();
        const auto result = pl_tex_create(gpu, &params);
        if (result) textures.push_back(result);
        return result;
    }
    pl_swapchain_frame target(const char* format, int width, int height, bool flipped = false) {
        pl_tex_params params{};
        params.w = width; params.h = height;
        params.format = pl_find_named_fmt(gpu, format);
        params.renderable = true; params.blit_dst = true; params.host_readable = true;
        if (!params.format || !(params.format->caps & PL_FMT_CAP_RENDERABLE) ||
            !(params.format->caps & PL_FMT_CAP_HOST_READABLE)) return {};
        const auto result = pl_tex_create(gpu, &params);
        if (result) textures.push_back(result);
        pl_swapchain_frame surface{};
        surface.fbo = result;
        surface.flipped = flipped;
        surface.color_repr = pl_color_repr_rgb;
        surface.color_repr.alpha = PL_ALPHA_INDEPENDENT;
        surface.color_repr.bits.sample_depth = surface.color_repr.bits.color_depth = params.format->component_depth[0];
        surface.color_space = pl_color_space_srgb;
        return surface;
    }
    std::vector<std::byte> download(pl_tex texture) {
        std::vector<std::byte> pixels(size_t(texture->params.w) * texture->params.h * texture->params.format->texel_size);
        VkFormat actual = VK_FORMAT_UNDEFINED;
        VkImageUsageFlags usage = 0;
        EXPECT_NE(pl_vulkan_unwrap(gpu, texture, &actual, &usage), VK_NULL_HANDLE);
        // Read back only an attachment CREATED with host_readable/TRANSFER_SRC.
        // No copy/readback is attempted from a normal swapchain image.
        EXPECT_TRUE(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        EXPECT_TRUE(texture->params.host_readable);
        pl_tex_transfer_params transfer{}; transfer.tex = texture; transfer.ptr = pixels.data();
        EXPECT_TRUE(pl_tex_download(gpu, &transfer));
        std::cout << "Presenter pixel readback: VkFormat=" << int(actual) << " plformat=" << texture->params.format->name
                  << " " << texture->params.w << "x" << texture->params.h << '\n';
        return pixels;
    }
    std::array<float,4> pixel(const std::vector<std::byte>& pixels, pl_tex texture, int x, int y) {
        const auto fmt = texture->params.format;
        uint64_t packed = 0;
        std::memcpy(&packed, pixels.data() + (size_t(y) * texture->params.w + x) * fmt->texel_size, fmt->texel_size);
        std::array<float,4> rgba{};
        int offset = 0;
        for (int i = 0; i < fmt->num_components; ++i) {
            const uint64_t mask = (uint64_t(1) << fmt->host_bits[i]) - 1;
            rgba[fmt->sample_order[i]] = float((packed >> offset) & mask) / float(mask);
            offset += fmt->host_bits[i];
        }
        return rgba;
    }
};

struct Lab {
    double l, a, b;
};

Lab labD65(double r, double g, double b) {
    const auto linear = [](double c) {
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    r = linear(r);
    g = linear(g);
    b = linear(b);
    const auto f = [](double t) { return t > 216. / 24389 ? std::cbrt(t) : (24389. / 27 * t + 16) / 116; };
    const double x = f((.4124564 * r + .3575761 * g + .1804375 * b) / .95047);
    const double y = f(.2126729 * r + .7151522 * g + .072175 * b);
    const double z = f((.0193339 * r + .119192 * g + .9503041 * b) / 1.08883);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}

// CIEDE2000 with unit parametric factors, angles in degrees.
double deltaE00(Lab p, Lab q) {
    constexpr double rad = std::numbers::pi / 180;
    const auto sq = [](double x) { return x * x; };
    const auto weight = [](double c) {
        double t = std::pow(c / 25, 7);
        return std::sqrt(t / (1 + t));
    };
    const double g = (1 - weight((std::hypot(p.a, p.b) + std::hypot(q.a, q.b)) / 2)) / 2;
    p.a *= 1 + g;
    q.a *= 1 + g;
    const double c1 = std::hypot(p.a, p.b), c2 = std::hypot(q.a, q.b);
    const double h1 = std::fmod(std::atan2(p.b, p.a) / rad + 360, 360);
    const double h2 = std::fmod(std::atan2(q.b, q.a) / rad + 360, 360);
    double dh = h2 - h1, h = (h1 + h2) / 2;
    if (c1 * c2 == 0) {
        dh = 0;
        h = h1 + h2;
    } else if (std::abs(dh) > 180) {
        dh += dh > 0 ? -360 : 360;
        h += h < 180 ? 180 : -180;
    }
    const double t = 1 - .17 * std::cos((h - 30) * rad) + .24 * std::cos(2 * h * rad) +
                     .32 * std::cos((3 * h + 6) * rad) - .20 * std::cos((4 * h - 63) * rad);
    const double c = (c1 + c2) / 2, l2 = sq((p.l + q.l) / 2 - 50);
    const double dl = (q.l - p.l) / (1 + .015 * l2 / std::sqrt(20 + l2));
    const double dc = (c2 - c1) / (1 + .045 * c);
    const double dH = 2 * std::sqrt(c1 * c2) * std::sin(dh * rad / 2) / (1 + .015 * c * t);
    const double rt = -2 * weight(c) * std::sin(60 * rad * std::exp(-sq((h - 275) / 25)));
    return std::sqrt(sq(dl) + sq(dc) + sq(dH) + rt * dc * dH);
}

TEST(ColorDifferenceTest, StandardPairs) {
    EXPECT_NEAR(deltaE00({50, 2.6772, -79.7751}, {50, 0, -82.7485}), 2.0425, 0.0001);
    EXPECT_NEAR(deltaE00({50, 0, 0}, {50, -1, 2}), 2.3669, 0.0001);
}

TEST_F(VideoPresenterPixelTest, ManagedSdrPatchesAndLocalOverlay) {
    using namespace heisenberg;
    // Linear Rec.2020 in nit. Neutral ramp, warm skin-like patches, then wide-gamut colors.
    constexpr float patches[][3]{{0, 0, 0},       {1, 1, 1},       {18, 18, 18},       {100, 100, 100},
                                 {203, 203, 203}, {500, 500, 500}, {1000, 1000, 1000}, {4000, 4000, 4000},
                                 {36, 19, 12},    {58, 33, 23},    {9, 4, 3},          {30, 25, 12},
                                 {14, 35, 18},    {15, 20, 52},    {30, 55, 54},       {55, 40, 9},
                                 {105, 59, 42},   {95, 12, 6},     {5, 85, 7},         {15, 20, 130},
                                 {30, 150, 180},  {210, 150, 9}};
    constexpr int w = 16 * std::size(patches), h = 16;
    std::vector<float> rgba(w * h * 4, 1);
    for (int i = 0; i < w * h; ++i) {
        for (int c = 0; c < 3; ++c) {
            rgba[i * 4 + c] = patches[i % w / 16][c] / 203;
        }
    }
    ColorOutputRequest output;
    output.video = {true, true, false, 1000, false};
    output.colorSpace = "Linear Rec.2020";
    output.view = "Un-tone-mapped";
    auto sdr = target("rgba8", w, h);
    ASSERT_TRUE(sdr.fbo);
    // Feed the same scene to the actual SDR export converter, before encoding.
    auto raw = std::shared_ptr<AVFrame>(av_frame_alloc(), [](auto* f) { av_frame_free(&f); });
    raw->width = w;
    raw->height = h;
    raw->format = AV_PIX_FMT_RGBAF32;
    raw->color_primaries = AVCOL_PRI_BT2020;
    raw->color_trc = AVCOL_TRC_LINEAR;
    raw->color_range = AVCOL_RANGE_JPEG;
    raw->colorspace = AVCOL_SPC_RGB;
    ASSERT_EQ(av_frame_get_buffer(raw.get(), 32), 0);
    for (int y = 0; y < h; ++y) {
        auto* dst = reinterpret_cast<float*>(raw->data[0] + y * raw->linesize[0]);
        for (int x = 0; x < w * 4; ++x) {
            dst[x] = rgba[y * w * 4 + x] * (x % 4 == 3 ? 1.f : 2.03f);
        }
    }
    RenderEngine engine;
    std::string error;
    ASSERT_TRUE(engine.initialize(&error)) << error;
    RenderRequest request;
    request.source = VideoFrame::wrap(raw);
    request.sourceMode = true;
    request.settings = TimelineSettings::fromTimelineSettings(w, h, 24);
    auto rendered = engine.renderOutput(request, output, &error);
    ASSERT_TRUE(rendered) << error;
    // Both branches start at the exact same rendered frame. Re-upload its
    // losslessly expanded floats into the fixture's independent Vulkan wrapper.
    auto pixels = engine.download(rendered, DownloadFormat::RgbaFloat, &error);
    ASSERT_TRUE(pixels) << error;
    for (int y = 0; y < h; ++y) {
        std::memcpy(&rgba[y * w * 4], pixels->data[0] + y * pixels->linesize[0], w * 4 * sizeof(float));
    }
    auto src = source(rgba, w, h);
    ASSERT_TRUE(src);
    // CPU reference frozen independently of the GPU: solve the RGB->XYZ
    // matrices from the BT.2020 and BT.709 xy primaries at D65, convert
    // in-gamut patches, evaluate the agreed highlight levels, encode sRGB.
    constexpr int reference[][3]{{0, 0, 0},       {25, 25, 25},    {118, 118, 118}, {245, 245, 245},
                                 {246, 246, 246}, {248, 248, 248}, {250, 250, 250}, {253, 253, 253},
                                 {184, 114, 93},  {225, 149, 127}, {99, 52, 47},    {158, 136, 91},
                                 {31, 165, 113},  {86, 125, 197},  {103, 201, 195}, {214, 167, 63}};
    // Six out-of-gamut samples additionally check libplacebo's perceptual
    // gamut compression against a fixed local regression baseline.
    constexpr int wide[][3]{{255, 193, 168}, {255, 74, 62}, {0, 241, 61},
                            {85, 123, 255},  {0, 249, 255}, {255, 247, 52}};
    static_assert(std::size(reference) + std::size(wide) == std::size(patches));
    std::vector<std::byte> mapped;
    for (bool alternative : {true, false}) {
        output.video.bt2390 = alternative;
        ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, output, sdr));
        mapped = download(sdr.fbo);
        double total = 0, maximum = 0, skin = 0;
        for (size_t i = 0; i < std::size(patches); ++i) {
            auto v = pixel(mapped, sdr.fbo, static_cast<int>(16 * i) + 8, 8);
            auto ref = i < std::size(reference) ? reference[i] : wide[i - std::size(reference)];
            auto diff =
                deltaE00(labD65(v[0], v[1], v[2]), labD65(ref[0] / 255., ref[1] / 255., ref[2] / 255.));
            if (i < std::size(reference)) {
                total += diff;
                maximum = std::max(maximum, diff);
                if (i >= 8 && i <= 10) {
                    skin += diff;
                }
            } else if (!alternative) {
                EXPECT_LE(diff, 3.) << "wide patch " << i;
            }
        }
        std::cout << (alternative ? "BT.2390" : "Spline") << " D65 CIEDE2000 mean/max "
                  << total / std::size(reference) << "/" << maximum << ", warm patches mean " << skin / 3
                  << '\n';
        if (!alternative) {
            EXPECT_LE(total / std::size(reference), 1.);
            EXPECT_LE(maximum, 3.);
        }
        ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, output, sdr));
        EXPECT_EQ(download(sdr.fbo), mapped);
    }
    auto yuv = VideoEncoder::reserveInput(w, h, false, VideoStandard::Sdr);
    PlaceboConverter converter;
    converter.download(rendered, *yuv);
    double maxCodeError = 0;
    for (int x = 8; x < w; x += 16) {
        auto code = [&](int p) {
            return yuv->data[p][(8 >> int(p > 0)) * yuv->linesize[p] + (x >> int(p > 0))];
        };
        double y = (code(0) - 16.) / 219, u = (code(1) - 128.) / 224, v = (code(2) - 128.) / 224;
        double rgb[]{y + 1.5748 * v, y - 0.187324 * u - 0.468124 * v, y + 1.8556 * u};
        auto preview = pixel(mapped, sdr.fbo, x, 8);
        for (int c = 0; c < 3; ++c) {
            auto linearized = std::pow(std::clamp(rgb[c], 0., 1.), 2.4);
            maxCodeError = std::max(maxCodeError, 255. * std::abs(encodeSrgb(linearized) - preview[c]));
            EXPECT_NEAR(encodeSrgb(linearized), preview[c], 3. / 255) << x / 16 << " " << c;
        }
    }
    std::cout << "SDR preview vs pre-encode max sRGB code error " << maxCodeError << '\n';
    for (int i = 0; i < w * h; ++i) {
        if (i % w >= w - 16) {
            for (int c = 0; c < 3; ++c) {
                rgba[i * 4 + c] = 35;
            }
        }
    }
    auto overlay = source(rgba, w, h);
    ASSERT_TRUE(overlay);
    ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, overlay, output, sdr));
    auto changed = download(sdr.fbo);
    for (int x = 8; x < w - 16; x += 16) {
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(pixel(mapped, sdr.fbo, x, 8)[c], pixel(changed, sdr.fbo, x, 8)[c], 1.001 / 255);
        }
    }
}

TEST(MonitorSelectionTest, ValidatesActualPathAndRecoversOnTheSameDisplay) {
    using namespace heisenberg::output;
    MonitorSelection selection;
    DisplayState display{nullptr, true, true, 1300, 240};
    const SurfaceModes all{true, true, true, true};
    selection.begin(MonitorMode::Auto, true, true, display, all);
    EXPECT_EQ(selection.candidate(), MonitorPath::ScRgb);
    EXPECT_FALSE(selection.actual());
    selection.reject();
    EXPECT_EQ(selection.candidate(), MonitorPath::Pq);
    selection.confirm();
    EXPECT_EQ(selection.actual(), MonitorPath::Pq);
    EXPECT_TRUE(selection.retryNeeded());
    selection.reject();
    EXPECT_FALSE(selection.actual());
    EXPECT_EQ(selection.candidate(), MonitorPath::Sdr);
    selection.confirm();
    EXPECT_TRUE(selection.status().starts_with("SDR ("));
    selection.reject();
    EXPECT_TRUE(selection.paused());
    EXPECT_FALSE(selection.actual());
    selection.begin(MonitorMode::Auto, true, true, display, all);
    selection.confirm();
    EXPECT_EQ(selection.actual(), MonitorPath::ScRgb);
    EXPECT_FALSE(selection.retryNeeded());
    selection.begin(MonitorMode::Sdr, true, true, display, all);
    EXPECT_EQ(selection.candidate(), MonitorPath::Sdr);
    selection.begin(MonitorMode::Auto, true, false, display, all);
    EXPECT_EQ(selection.candidate(), MonitorPath::Sdr);
    selection.begin(MonitorMode::Hdr, true, false, display, all);
    EXPECT_EQ(selection.candidate(), MonitorPath::ScRgb);
    selection.begin(MonitorMode::Hdr, true, true, display, {true, true, false, true});
    EXPECT_EQ(selection.candidate(), MonitorPath::Pq);
    selection.begin(MonitorMode::Hdr, false, true, display, all);
    EXPECT_EQ(selection.candidate(), MonitorPath::Sdr);
    selection.begin(MonitorMode::Hdr, true, true, display, {false, true, true, true});
    EXPECT_EQ(selection.candidate(), MonitorPath::Sdr);
    display.active = false;
    selection.begin(MonitorMode::Hdr, true, true, display, all);
    selection.confirm();
    EXPECT_EQ(selection.status(), "SDR (Windows HDR inactive)");
    selection.begin(MonitorMode::Hdr, true, true, display, {true, false, true, true});
    EXPECT_TRUE(selection.paused());
    selection.confirm();
    EXPECT_FALSE(selection.actual());
}

TEST_F(VideoPresenterPixelTest, ManagedRequiresActualStorageAndSignalDepthToAgree) {
    auto src = source(std::vector<float>(4 * 4, 1), 2, 2);
    ASSERT_TRUE(src);
    ColorOutputRequest video;
    video.video = {true, true, false, 1000};
    video.colorSpace = "Linear Rec.2020";
    for (auto format : {"rgba8", "rgb10a2", "rgba16f"}) {
        auto surface = target(format, 2, 2);
        ASSERT_TRUE(surface.fbo);
        const auto bits = surface.color_repr.bits.color_depth;
        if (bits == 10) {
            surface.color_space = pl_color_space_hdr10;
        }
        if (bits == 16) {
            surface.color_space.transfer = PL_COLOR_TRC_SCRGB;
        }
        const int wrong = bits == 8 ? 10 : 8;
        for (auto [sample, signal] : {std::pair{wrong, wrong}, std::pair{wrong, 0}, std::pair{0, wrong}}) {
            surface.color_repr.bits.sample_depth = sample;
            surface.color_repr.bits.color_depth = signal;
            EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, src, video, surface)) << format;
        }
        surface.color_repr.bits = {};
        EXPECT_TRUE(blitPresentationFrame(gpu, *blitter, src, video, surface)) << format;
    }
}

TEST_F(VideoPresenterPixelTest, ManagedScRgbRetainsNegativeAndSuperwhiteComponents) {
    auto src = source({0, 1, 0, 1, 1, 0, 0, 1}, 2, 1);
    auto linear = target("rgba16f", 2, 1);
    ASSERT_TRUE(src && linear.fbo);
    linear.color_space.transfer = PL_COLOR_TRC_SCRGB;
    ColorOutputRequest video;
    video.video = {true, true, false, 10000};
    video.video.dither = false;
    video.colorSpace = "Linear Rec.2020";
    ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, video, linear));
    auto data = download(linear.fbo);
    auto channel = [&](int c) {
        if (linear.fbo->params.format->host_bits[0] == 32) {
            float value{};
            std::memcpy(&value, data.data() + 4 * c, 4);
            return value;
        }
        uint16_t word{};
        std::memcpy(&word, data.data() + 2 * c, 2);
        const int exponent = (word >> 10) & 31;
        return (word & 0x8000 ? -1.f : 1.f) *
               std::ldexp((exponent ? 1.f : 0.f) + float(word & 1023) / 1024, std::max(exponent, 1) - 15);
    };
    // Linear D65 BT.2020 to BT.709, followed by 203/80 scRGB scaling.
    EXPECT_NEAR(channel(0), -0.58764 * 203 / 80, 0.025);
    EXPECT_NEAR(channel(1), 1.1329 * 203 / 80, 0.025);
    EXPECT_NEAR(channel(4), 1.6605 * 203 / 80, 0.025);
    EXPECT_NEAR(channel(5), -0.12455 * 203 / 80, 0.025);
}

TEST_F(VideoPresenterPixelTest, ManagedVideoMapsOnceAcrossSdrPqAndScRgb) {
    constexpr int w = 8, h = 2;
    const std::array<float, w> nits{0, 1, 18, 100, 203, 500, 1000, 4000};
    std::vector<float> rgba(w * h * 4, 1);
    for (int i = 0; i < w * h; ++i) {
        for (int c = 0; c < 3; ++c) {
            rgba[i * 4 + c] = nits[i % w] / 203;
        }
    }
    auto src = source(rgba, w, h);
    ASSERT_TRUE(src);
    ColorOutputRequest video;
    video.video = {true, true, false, 10000};
    video.video.dither = false;
    video.colorSpace = "Linear Rec.2020";
    auto linear = target("rgba16f", w, h);
    ASSERT_TRUE(linear.fbo);
    linear.color_space.transfer = PL_COLOR_TRC_SCRGB;
    ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, video, linear));
    auto data = download(linear.fbo);
    // 203/80 = 2.5375, 1000/80 = 12.5 in IEEE binary16.
    auto half = [&](int i) {
        uint16_t word{};
        if (linear.fbo->params.format->host_bits[0] == 32) {
            float value{};
            std::memcpy(&value, data.data() + 16 * i, 4);
            return value;
        }
        std::memcpy(&word, data.data() + 8 * i, 2);
        return float(std::ldexp(1.f + (word & 1023) / 1024.f, int(word >> 10) - 15));
    };
    EXPECT_NEAR(half(4), 203.f / 80, 0.025);
    EXPECT_NEAR(half(6), 1000.f / 80, 0.125);
    auto pq = target("rgb10a2", w, h);
    ASSERT_TRUE(pq.fbo);
    pq.color_space = pl_color_space_hdr10;
    ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, video, pq));
    auto encoded = download(pq.fbo);
    EXPECT_NEAR(pixel(encoded, pq.fbo, 4, 0)[0], 0.58069f, 0.002);
    EXPECT_NEAR(pixel(encoded, pq.fbo, 6, 0)[0], 0.751827f, 0.002);
    auto sdr = target("rgba8", w, h);
    ASSERT_TRUE(sdr.fbo);
    for (bool bt2390 : {false, true}) {
        video.video.bt2390 = bt2390;
        ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, src, video, sdr));
        auto mapped = download(sdr.fbo);
        float last = -1;
        std::cout << (bt2390 ? "BT.2390" : "Spline");
        for (int i = 0; i < w; ++i) {
            auto v = pixel(mapped, sdr.fbo, i, 0);
            EXPECT_GT(v[0], last);
            if (!bt2390 && i == 2) {
                EXPECT_NEAR(v[0], encodeSrgb(0.18f), 1.1 / 255);
            }
            if (!bt2390 && i == 3) {
                EXPECT_NEAR(v[0], encodeSrgb(0.91f), 1.1 / 255);
            }
            EXPECT_NEAR(v[0], v[1], 2.f / 255);
            EXPECT_NEAR(v[0], v[2], 2.f / 255);
            last = v[0];
            std::cout << " " << int(v[0] * 255 + 0.5);
        }
        std::cout << std::endl;
    }
}

TEST_F(VideoPresenterPixelTest, EncodedSrgbGraySurvivesActualFinalBlitWithoutDoubleTransfer) {
    constexpr std::array levels{0.0f, 0.003f, 0.018f, 0.09f, 0.18f, 0.5f, 0.75f, 1.0f};
    std::vector<float> pixels;
    for (float level : levels) pixels.insert(pixels.end(), {level, level, level, 1.0f});
    auto input = source(pixels, int(levels.size()), 1); ASSERT_NE(input, nullptr);
    const ColorOutputRequest selection{"sRGB - Display", "Un-tone-mapped", {}};
    for (const char* name : {"rgba8", "bgra8", "rgb10a2", "bgr10a2"}) {
        SCOPED_TRACE(name);
        auto surface = target(name, int(levels.size()), 1);
        ASSERT_NE(surface.fbo, nullptr);
        std::string error;
        ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, input, selection, surface, &error)) << error;
        auto values = download(surface.fbo);
        const float quantum = 1.0f / ((1 << surface.fbo->params.format->component_depth[0]) - 1);
        for (size_t x = 0; x < levels.size(); ++x) {
            const auto actual = pixel(values, surface.fbo, int(x), 0);
            for (int c = 0; c < 3; ++c) EXPECT_NEAR(actual[c], levels[x], 2.0f * quantum) << "gray " << x;
            EXPECT_FLOAT_EQ(actual[3], 1.0f);
        }
        // A second sRGB encoding would send 0.18 to ~0.461, decoding twice
        // would send it to ~0.027. The final attachment must contain ~0.18.
        EXPECT_GT(std::abs(pixel(values, surface.fbo, 4, 0)[0] - encodeSrgb(0.18f)), 0.2f);
    }
}

TEST_F(VideoPresenterPixelTest, Rec1886OutputIsAdaptedToSrgbExactlyOnce) {
    constexpr std::array levels{0.0f, 0.01f, 0.05f, 0.18f, 0.5f, 0.75f, 1.0f};
    std::vector<float> pixels;
    for (float level : levels) pixels.insert(pixels.end(), {level, level, level, 1.0f});
    auto input = source(pixels, int(levels.size()), 1); ASSERT_NE(input, nullptr);
    auto surface = target("rgba8", int(levels.size()), 1); ASSERT_NE(surface.fbo, nullptr);
    std::string error;
    ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, input,
        {"Rec.1886 Rec.709 - Display", "Un-tone-mapped", {}}, surface, &error)) << error;
    auto values = download(surface.fbo);
    for (size_t x = 0; x < levels.size(); ++x) {
        const float expected = encodeSrgb(std::pow(levels[x], 2.4f));
        for (int c = 0; c < 3; ++c) EXPECT_NEAR(pixel(values, surface.fbo, int(x), 0)[c], expected, 2.0f / 255.0f) << "gray " << x;
    }
}

TEST_F(VideoPresenterPixelTest, ExplicitRec1886VideoPreviewPreservesGrayAndColorCodesOnEightAndTenBitUnorm) {
    constexpr std::array levels{0.0f, 0.01f, 0.05f, 0.18f, 0.5f, 0.75f, 1.0f};
    std::vector<std::array<float,4>> reference;
    for (float level : levels) reference.push_back({level, level, level, 1.0f});
    // Asymmetric RGB patches catch channel swaps and an accidental transfer
    // change that a white/primary-only color bar could not detect.
    for (const auto& patch : std::array<std::array<float,4>,8>{{
             {1,0,0,1}, {0,1,0,1}, {0,0,1,1}, {1,1,0,1},
             {0,1,1,1}, {1,0,1,1}, {0.18f,0.5f,0.75f,1}, {0.75f,0.05f,0.01f,1}}})
        reference.push_back(patch);
    std::vector<float> pixels;
    for (const auto& patch : reference) pixels.insert(pixels.end(),patch.begin(),patch.end());
    auto input = source(pixels,int(reference.size()),1); ASSERT_NE(input,nullptr);
    const ColorOutputRequest selection{"Rec.1886 Rec.709 - Display", "Un-tone-mapped", {},
        ColorOutputIntent::CodePreserving};
    for (const char* name : {"rgba8", "bgra8", "rgb10a2", "bgr10a2"}) {
        SCOPED_TRACE(name);
        auto surface = target(name,int(reference.size()),1); ASSERT_NE(surface.fbo,nullptr);
        std::string error;
        ASSERT_TRUE(blitPresentationFrame(gpu,*blitter,input,selection,surface,&error)) << error;
        const auto values = download(surface.fbo);
        const float quantum = 1.0f / ((1 << surface.fbo->params.format->component_depth[0]) - 1);
        for (size_t x=0; x<reference.size(); ++x) {
            const auto actual = pixel(values,surface.fbo,int(x),0);
            for (int c=0; c<3; ++c)
                EXPECT_NEAR(actual[c],reference[x][c],2.0f*quantum) << "patch=" << x << " channel=" << c;
            EXPECT_FLOAT_EQ(actual[3],1.0f);
        }
        // Colorimetric Rec1886 deliberately differs at midgray. The preview
        // exception must be numeric identity rather than the old sRGB(x^2.4).
        EXPECT_GT(std::abs(pixel(values,surface.fbo,3,0)[0]-encodeSrgb(std::pow(0.18f,2.4f))),0.03f);
    }
}

TEST_F(VideoPresenterPixelTest, PreviewIntentOnlyBypassesTheExplicitRec1886UntoneDisplayWhitelist) {
    auto input = source({0.18f,0.18f,0.18f,1},1,1); ASSERT_NE(input,nullptr);
    for (const auto& selection : std::array<ColorOutputRequest,4>{{
             {"sRGB - Display", "Un-tone-mapped", {}, ColorOutputIntent::CodePreserving},
             {{}, {}, "sRGB Encoded Rec.709 (sRGB)", ColorOutputIntent::CodePreserving},
             {"Rec.1886 Rec.709 - Display", "ACES 2.0 - SDR 100 nits (Rec.709)", {}, ColorOutputIntent::CodePreserving},
             {{}, {}, "Rec.1886 Rec.709 - Display", ColorOutputIntent::CodePreserving}}}) {
        SCOPED_TRACE(testing::Message() << selection.display << ' ' << selection.view << ' ' << selection.colorSpace);
        auto surface = target("rgba8",1,1); ASSERT_NE(surface.fbo,nullptr);
        std::string error;
        ASSERT_TRUE(blitPresentationFrame(gpu,*blitter,input,selection,surface,&error)) << error;
        const auto values = download(surface.fbo);
        const bool srgb = selection.display == "sRGB - Display" || selection.colorSpace == "sRGB Encoded Rec.709 (sRGB)";
        const float expected = srgb ? 0.18f : encodeSrgb(std::pow(0.18f,2.4f));
        for (int c=0; c<3; ++c) EXPECT_NEAR(pixel(values,surface.fbo,0,0)[c],expected,2.0f/255.0f);
    }
}

TEST_F(VideoPresenterPixelTest, VideoPreviewIntentDoesNotPermitHdrUnknownOrNonSdrSurfaceContracts) {
    auto input = source({0.18f,0.5f,0.75f,1},1,1); ASSERT_NE(input,nullptr);
    auto surface = target("rgba8",1,1); ASSERT_NE(surface.fbo,nullptr);
    const ColorOutputRequest selection{"Rec.1886 Rec.709 - Display", "Un-tone-mapped", {},
        ColorOutputIntent::CodePreserving};
    std::string error;
    for (const auto& unsupported : std::array<ColorOutputRequest,6>{{
             {{}, {}, {}, ColorOutputIntent::CodePreserving},
             {"unknown display", "Un-tone-mapped", {}, ColorOutputIntent::CodePreserving},
             {"Rec.2100-PQ - Display", "Un-tone-mapped", {}, ColorOutputIntent::CodePreserving},
             {"Rec.2100-HLG - Display", "Un-tone-mapped", {}, ColorOutputIntent::CodePreserving},
             {{}, {}, "ACEScg", ColorOutputIntent::CodePreserving},
             {{}, {}, "Linear Rec.709 (sRGB)", ColorOutputIntent::CodePreserving}}}) {
        EXPECT_FALSE(blitPresentationFrame(gpu,*blitter,input,unsupported,surface,&error));
        EXPECT_FALSE(error.empty());
    }
    for (auto transfer : {PL_COLOR_TRC_UNKNOWN, PL_COLOR_TRC_PQ, PL_COLOR_TRC_HLG, PL_COLOR_TRC_LINEAR, PL_COLOR_TRC_SCRGB}) {
        auto invalid = surface; invalid.color_space.transfer = transfer;
        EXPECT_FALSE(blitPresentationFrame(gpu,*blitter,input,selection,invalid,&error));
        EXPECT_FALSE(error.empty());
    }
    auto wide = surface; wide.color_space.primaries = PL_COLOR_PRIM_BT_2020;
    EXPECT_FALSE(blitPresentationFrame(gpu,*blitter,input,selection,wide,&error));
    auto limited = surface; limited.color_repr.levels = PL_COLOR_LEVELS_LIMITED;
    EXPECT_FALSE(blitPresentationFrame(gpu,*blitter,input,selection,limited,&error));
    auto floating = target("rgba16f",1,1); ASSERT_NE(floating.fbo,nullptr);
    EXPECT_FALSE(blitPresentationFrame(gpu,*blitter,input,selection,floating,&error));
}

TEST_F(VideoPresenterPixelTest, SurfaceFlipPhysicalExtentLetterboxAndComponentOrderAreHonored) {
    const std::vector<float> pixels{
        0.1f,0.2f,0.3f,1, 0.1f,0.2f,0.3f,1, 0.1f,0.2f,0.3f,1, 0.1f,0.2f,0.3f,1,
        0.6f,0.7f,0.8f,1, 0.6f,0.7f,0.8f,1, 0.6f,0.7f,0.8f,1, 0.6f,0.7f,0.8f,1};
    auto input = source(pixels, 4, 2); ASSERT_NE(input, nullptr);
    for (bool flip : {false, true}) {
        auto surface = target("bgra8", 4, 6, flip); ASSERT_NE(surface.fbo, nullptr);
        std::string error;
        ASSERT_TRUE(blitPresentationFrame(gpu, *blitter, input, {"sRGB - Display", "Un-tone-mapped", {}}, surface, &error)) << error;
        auto values = download(surface.fbo);
        // 2:1 content is centered at native size in the actual 4x6 attachment:
        // y=[2,4). No scaler can blur the two asymmetric reference rows.
        for (int y : {0, 1, 4, 5})
            for (int c = 0; c < 3; ++c) EXPECT_NEAR(pixel(values, surface.fbo, 2, y)[c], 0.0f, 1.0f / 255.0f);
        const auto top = pixel(values, surface.fbo, 2, flip ? 3 : 2);
        const auto bottom = pixel(values, surface.fbo, 2, flip ? 2 : 3);
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(top[c], 0.1f * (c + 1), 2.0f / 255.0f);
            EXPECT_NEAR(bottom[c], 0.6f + 0.1f * c, 2.0f / 255.0f);
        }
    }
}

TEST_F(VideoPresenterPixelTest, UnsupportedSourceAndHdrScRgbOrUnknownSurfaceFailBeforeRendering) {
    auto input = source({0.5f,0.5f,0.5f,1}, 1, 1); ASSERT_NE(input, nullptr);
    auto surface = target("rgba8", 1, 1); ASSERT_NE(surface.fbo, nullptr);
    const ColorOutputRequest selection{"sRGB - Display", "Un-tone-mapped", {}};
    std::string error;
    for (const ColorOutputRequest unsupported : {ColorOutputRequest{},
         ColorOutputRequest{"Rec.2100-PQ - Display", "Un-tone-mapped", {}},
         ColorOutputRequest{{}, {}, "ACEScg"}}) {
        EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, input, unsupported, surface, &error));
        EXPECT_FALSE(error.empty());
    }
    for (auto transfer : {PL_COLOR_TRC_UNKNOWN, PL_COLOR_TRC_PQ, PL_COLOR_TRC_HLG, PL_COLOR_TRC_LINEAR, PL_COLOR_TRC_SCRGB}) {
        auto invalid = surface; invalid.color_space.transfer = transfer;
        EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, input, selection, invalid, &error));
        EXPECT_FALSE(error.empty());
    }
    auto wide = surface; wide.color_space.primaries = PL_COLOR_PRIM_BT_2020;
    EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, input, selection, wide, &error));
    auto limited = surface; limited.color_repr.levels = PL_COLOR_LEVELS_LIMITED;
    EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, input, selection, limited, &error));
    auto floating = target("rgba16f", 1, 1); ASSERT_NE(floating.fbo, nullptr);
    EXPECT_FALSE(blitPresentationFrame(gpu, *blitter, input, selection, floating, &error));
}
} // namespace
