#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboShaderCache.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
using namespace heisenberg;
using namespace heisenberg::renderer;
namespace fs = std::filesystem;

class PlaceboCacheTest : public testing::Test {
  protected:
    static constexpr auto variable = L"HEISENBERG_LIBPLACEBO_CACHE_DIR";
    fs::path root;
    std::wstring previous;

    void SetUp() override {
        const auto size = GetEnvironmentVariableW(variable, nullptr, 0);
        if (size) {
            previous.resize(size);
            previous.resize(GetEnvironmentVariableW(variable, previous.data(), size));
        }
        const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path =
            fs::temp_directory_path() /
            (L"heisenberg-着色器-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(id));
        ASSERT_TRUE(fs::create_directory(path));
        root = path;
        ASSERT_TRUE(SetEnvironmentVariableW(variable, root.c_str()));
    }

    void TearDown() override {
        EXPECT_TRUE(SetEnvironmentVariableW(variable, previous.empty() ? nullptr : previous.c_str()));
        if (!root.empty()) {
            fs::remove_all(root);
        }
    }

    static void insert(PlaceboShaderCache& cache) {
        std::array<uint8_t, 4> bytes{1, 2, 3, 4};
        pl_cache_obj obj{19, bytes.data(), bytes.size()};
        ASSERT_TRUE(pl_cache_try_set(cache.get(), &obj));
        ASSERT_EQ(pl_cache_objects(cache.get()), 1);
    }
};

TEST_F(PlaceboCacheTest, RoundTripSkipsUnchangedAndReplacesCorruptFiles) {
    const auto file = root / "nested" / "shaders.bin";
    {
        PlaceboShaderCache cache(file);
        EXPECT_GT(cache.get()->params.max_object_size, 0u);
        EXPECT_GE(cache.get()->params.max_total_size, cache.get()->params.max_object_size);
        insert(cache);
    }
    ASSERT_TRUE(fs::is_regular_file(file));
    fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::hours(1));
    const auto original = fs::last_write_time(file);
    {
        PlaceboShaderCache cache(file);
        pl_cache_obj obj{19};
        ASSERT_TRUE(pl_cache_get(cache.get(), &obj));
        EXPECT_EQ(obj.size, 4u);
        EXPECT_EQ(static_cast<uint8_t*>(obj.data)[0], 1);
        pl_cache_set(cache.get(), &obj);
    }
    EXPECT_EQ(fs::last_write_time(file), original);
    {
        std::fstream fileStream(file, std::ios::binary | std::ios::in | std::ios::out);
        fileStream.seekp(-1, std::ios::end);
        fileStream.put('X');
    }
    {
        PlaceboShaderCache cache(file);
        EXPECT_EQ(pl_cache_objects(cache.get()), 0);
        insert(cache);
    }
    EXPECT_EQ(pl_cache_objects(PlaceboShaderCache(file).get()), 1);
    fs::resize_file(file, 3);
    EXPECT_EQ(pl_cache_objects(PlaceboShaderCache(file).get()), 0);
    fs::resize_file(file, 48u << 20);
    EXPECT_EQ(pl_cache_objects(PlaceboShaderCache(file).get()), 0);
}

TEST_F(PlaceboCacheTest, UnwritableLocationStillSupportsInMemoryObjects) {
    const auto blocker = root / "file";
    std::ofstream(blocker) << "existing";
    {
        PlaceboShaderCache cache(blocker / "shaders.bin");
        insert(cache);
    }
    EXPECT_EQ(fs::file_size(blocker), 8u);
}

TEST_F(PlaceboCacheTest, DisabledPersistenceKeepsAnInMemoryCache) {
    ASSERT_TRUE(SetEnvironmentVariableW(variable, L"off"));
    auto& ctx = D3D11Context::instance();
    ctx.createDevice();
    {
        auto cache = PlaceboShaderCache::forD3D11(ctx.device());
        ASSERT_TRUE(cache);
        insert(*cache);
    }
    EXPECT_TRUE(fs::is_empty(root));
    auto fresh = PlaceboShaderCache::forD3D11(ctx.device());
    ASSERT_TRUE(fresh);
    EXPECT_EQ(pl_cache_objects(fresh->get()), 0);
}

// Compile a real pass without depending on a swapchain or an encoder.
void renderPass(pl_gpu gpu) {
    std::array<uint8_t, 8 * 8 * 4> pixels{};
    pl_tex_params params{};
    params.w = params.h = 8;
    const auto caps = static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_RENDERABLE);
    params.format = pl_find_fmt(gpu, PL_FMT_UNORM, 4, 8, 8, caps);
    ASSERT_TRUE(params.format);
    params.sampleable = true;
    params.initial_data = pixels.data();
    auto src = pl_tex_create(gpu, &params);
    ASSERT_TRUE(src);
    params.w = params.h = 16;
    params.initial_data = nullptr;
    params.renderable = true;
    auto dst = pl_tex_create(gpu, &params);
    auto frame = [](pl_tex tex) {
        pl_frame result{};
        result.num_planes = 1;
        auto& plane = result.planes[0];
        plane.texture = tex;
        plane.components = 4;
        for (int i = 0; i < 4; ++i) {
            plane.component_mapping[i] = i;
        }
        result.color = pl_color_space_srgb;
        result.repr = pl_color_repr_rgb;
        return result;
    };
    const auto input = frame(src);
    const auto output = frame(dst);
    PlaceboRenderer renderer(gpu);
    EXPECT_TRUE(dst && renderer.render(&input, &output, PlaceboPass::Present));
    pl_gpu_finish(gpu);
    pl_tex_destroy(gpu, &dst);
    pl_tex_destroy(gpu, &src);
}

TEST_F(PlaceboCacheTest, SharedVulkanSessionsReloadActualShaderObjects) {
    auto& ctx = VulkanContext::instance();
    ctx.initLoader();
    ctx.createInstance();
    ctx.createDevice();
    VulkanResources vk{ctx.vkInstance(),          ctx.physicalDevice(), ctx.device(),
                       ctx.graphicsQueueFamily(), ctx.graphicsQueue(),  ctx.getInstanceProcAddr()};
    int count = 0;
    {
        PlaceboGpuContext first(vk);
        auto cache = PlaceboShaderCache::forVulkan(vk);
        ASSERT_TRUE(cache);
        EXPECT_EQ(pl_cache_objects(cache->get()), 0);
        {
            PlaceboGpuContext second(vk);
            EXPECT_EQ(cache, PlaceboShaderCache::forVulkan(vk));
            renderPass(second.plGpu());
        }
        count = pl_cache_objects(cache->get());
        ASSERT_GT(count, 0);
        EXPECT_TRUE(fs::is_empty(root));
    }
    ASSERT_FALSE(fs::is_empty(root));
    auto restored = PlaceboShaderCache::forVulkan(vk);
    ASSERT_TRUE(restored);
    EXPECT_EQ(pl_cache_objects(restored->get()), count);
    PlaceboGpuContext next(vk);
    renderPass(next.plGpu());
    EXPECT_EQ(pl_cache_objects(restored->get()), count);
}

TEST_F(PlaceboCacheTest, D3D11SessionReloadsActualShaderObjects) {
    auto& ctx = D3D11Context::instance();
    ctx.createDevice();
    int count = 0;
    {
        resource::PlaceboVideoSession session;
        ASSERT_TRUE(session.acquire(ctx.device(), true));
        auto cache = PlaceboShaderCache::forD3D11(ctx.device());
        ASSERT_TRUE(cache);
        EXPECT_EQ(pl_cache_objects(cache->get()), 0);
        renderPass(session.gpu());
        count = pl_cache_objects(cache->get());
        ASSERT_GT(count, 0);
    }
    auto restored = PlaceboShaderCache::forD3D11(ctx.device());
    ASSERT_TRUE(restored);
    EXPECT_EQ(pl_cache_objects(restored->get()), count);
}
} // namespace
