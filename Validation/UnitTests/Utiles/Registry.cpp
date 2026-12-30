#include <Utiles/Performance/GpuPerformance.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace {
struct Counters {
    int starts{}, stops{}, begins{}, ends{}, frames{};
    bool gpuAlive{}, gpuEndedBeforeDestroy{};
};

struct FakeGpu final : Performance::IGpuPerformance {
    explicit FakeGpu(Counters& c) : counts(c) { counts.gpuAlive = true; }
    ~FakeGpu() override { counts.gpuAlive = false; }
    void begin(Performance::Zone& zone, Performance::Site&, VkCommandBuffer) override {
        struct Guard {
            explicit Guard(Counters& c) : counts(c) {}
            ~Guard() { counts.gpuEndedBeforeDestroy = counts.gpuAlive; }

            Counters& counts;
        };
        zone.emplace<Guard>(counts);
    }
    void collect(VkCommandBuffer) override {}

    Counters& counts;
};

struct Fake final : Performance::IPerformance {
    explicit Fake(Counters& c, bool ok = true) : counts(c), succeeds(ok) {}
    bool initialize(const Performance::Options&) override { ++counts.starts; return succeeds; }
    bool isActive() const noexcept override { return succeeds; }
    bool isConnected() const noexcept override { return succeeds; }
    bool shutdown() noexcept override { ++counts.stops; return true; }
    void begin(Performance::Zone& zone, Performance::Site& site) override {
        struct Guard {
            explicit Guard(Counters& c) : counters(c) {}
            ~Guard() { ++counters.ends; }

            Counters& counters;
        };
        EXPECT_STREQ(site.name, "Injected");
        ++counts.begins;
        zone.emplace<Guard>(counts);
    }
    void frame() override { ++counts.frames; }
    void thread(const char*) override {}
    void message(const char*) override {}
    void plot(const char*, double) override {}
    void allocate(const void*, size_t, const char*) override {}
    void release(const void*, const char*) override {}
    bool monitorAdapter(const uint8_t*) override { return false; }
    std::unique_ptr<Performance::IGpuPerformance> createGpuPerformance(const Performance::GpuPerformanceConfig&) override {
        return std::make_unique<FakeGpu>(counts);
    }

    Counters& counts;
    bool succeeds;
};

TEST(Performance, GpuScopeLifetime) {
    Counters counts;
    ASSERT_TRUE(Performance::registerInstance(std::make_unique<Fake>(counts)));
    {
        // No native calls. The fake only needs non-null handles to exercise the wrapper.
        auto gpu = std::make_unique<Performance::GpuPerformance>(
            reinterpret_cast<VkPhysicalDevice>(&counts), reinterpret_cast<VkDevice>(&counts),
            reinterpret_cast<VkQueue>(&counts), reinterpret_cast<VkCommandBuffer>(&counts), 64);
        PERF_GPU_SCOPE(*gpu, nullptr, "Pinned");
        gpu.reset();
        EXPECT_TRUE(counts.gpuAlive);
        EXPECT_FALSE(Performance::shutdown());
        EXPECT_TRUE(Performance::isConnected());
    }
    EXPECT_TRUE(counts.gpuEndedBeforeDestroy);
    EXPECT_FALSE(counts.gpuAlive);
    EXPECT_TRUE(Performance::shutdown());
    EXPECT_EQ(counts.stops, 1);
}

TEST(Performance, Registry) {
    Counters counts;
    EXPECT_FALSE(Performance::registerInstance(std::make_unique<Fake>(counts, false)));
    EXPECT_FALSE(Performance::active());
    EXPECT_EQ(counts.stops, 1);
    ASSERT_TRUE(Performance::registerInstance(std::make_unique<Fake>(counts)));
    EXPECT_FALSE(Performance::registerInstance(std::make_unique<Fake>(counts)));
    EXPECT_EQ(counts.starts, 2);
    {
        PERF_SCOPE("Injected");
        std::jthread([] { PERF_FRAME(); }).join();
        EXPECT_FALSE(Performance::shutdown());
        EXPECT_TRUE(Performance::active());
        EXPECT_EQ(counts.ends, 0);
    }
    EXPECT_EQ(counts.begins, 1);
    EXPECT_EQ(counts.ends, 1);
    EXPECT_TRUE(Performance::shutdown());
    EXPECT_TRUE(Performance::shutdown());
    EXPECT_FALSE(Performance::active());
    PERF_FRAME();
    EXPECT_EQ(counts.frames, 1);
    EXPECT_EQ(counts.stops, 2);
    int evaluated = 0;
    Performance::GpuPerformance gpu(nullptr, nullptr, nullptr, nullptr, 0);
    PERF_GPU_SCOPE((++evaluated, gpu), nullptr, "Inactive");
    EXPECT_EQ(evaluated, 0);
}
}
