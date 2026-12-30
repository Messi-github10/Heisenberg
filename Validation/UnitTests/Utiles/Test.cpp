#include <Utiles/Performance/IPerformance.hpp>
#if defined(TRACY_ENABLE) || defined(TRACY_IMPORTS) || defined(VK_VERSION_1_0) || defined(_WINDOWS_)
#error Public Performance interface leaked backend definitions or platform headers
#endif
#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <chrono>
using namespace std::chrono_literals;
namespace fs = std::filesystem;
static Performance::Options options;
static int count;
static char** args;

TEST(Performance, Interface) {
    static_assert(std::is_abstract_v<Performance::IPerformance>);
    EXPECT_FALSE(Performance::active());
    EXPECT_FALSE(Performance::isConnected());
    int calls = 0;
    PERF_ALLOC(nullptr, ++calls);
    PERF_THREAD((++calls, "Inactive"));
    PERF_MESSAGE((++calls, "Inactive"));
    PERF_PLOT("Inactive", ++calls);
    EXPECT_EQ(calls, 0);
#ifndef HB_PERFORMANCE_ENABLED
    PERF_GPU_SCOPE(noGpuRequired, noCommandRequired, "Disabled");
#endif
}

TEST(Performance, Inactive) {
    ASSERT_TRUE(Performance::initialize(count, args, options));
    EXPECT_FALSE(Performance::active());
    int evaluated = 0;
    PERF_FUNCTION();
    PERF_PLOT("Disabled", double(++evaluated));
    EXPECT_EQ(evaluated, 0);
    EXPECT_TRUE(Performance::shutdown());
}

#ifdef HB_PERFORMANCE_ENABLED
void runVulkan();
TEST(Performance, CpuMemory) {
    EXPECT_TRUE(Performance::isConnected());
    PERF_THREAD("Test.Main");
    PERF_MESSAGE("Starting workload");
    {
        PERF_SCOPE("Outer");
        std::jthread worker([] {
            PERF_THREAD("Test.Worker");
            PERF_SCOPE("Background");
            std::this_thread::sleep_for(20ms);
        });
        PERF_SCOPE("Inner");
        std::vector<unsigned char> bytes(16*1024*1024, 1);
        static constexpr char pool[] = "TestPool";
        PERF_ALLOC_NAMED(bytes.data(), bytes.size(), pool);
        std::this_thread::sleep_for(1100ms);
        PERF_FREE_NAMED(bytes.data(), pool);
    }
    PERF_FRAME();
}
TEST(Performance, Gpu) { runVulkan(); }
TEST(Performance, Failure) {
    EXPECT_FALSE(Performance::initialize(count, args, options));
    EXPECT_FALSE(Performance::active());
    EXPECT_FALSE(Performance::isConnected());
    EXPECT_TRUE(Performance::shutdown());
}
#endif

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    count = argc;
    args = argv;
    std::string mode = "Inactive";
    bool record = false;
    bool invalidDirectory = false;
    for (int i=1; i<argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--PerformanceAnalyze") record = true;
        if (arg == "--interface") mode = "Interface";
        if (arg == "--registry") mode = "Registry";
        if (arg.starts_with("--out=")) options.output = arg.substr(6);
        if (arg == "--cpu") mode = "CpuMemory";
        if (arg == "--gpu") mode = "Gpu";
        if (arg == "--missing") { options.capture = "missing-tool.exe"; mode = "Failure"; }
        if (arg == "--timeout") { options.timeoutMs = 0; mode = "Failure"; }
        if (arg == "--bad-output") { invalidDirectory = true; mode = "Failure"; }
        if (arg == "--existing-output") mode = "Failure";
    }
    if (invalidDirectory) options.output /= "cannot-create.tracy";
    if (record && mode == "Inactive") mode = "CpuMemory:Performance.Gpu";
    if (testing::GTEST_FLAG(filter) == "*") testing::GTEST_FLAG(filter) = "Performance." + mode;
    if (record && mode != "Failure" && !Performance::initialize(argc, argv, options)) return 2;
    const int result = RUN_ALL_TESTS();
    if (!Performance::shutdown() || result) return 1;
    return testing::UnitTest::GetInstance()->skipped_test_count() ? 77 : 0;
}
