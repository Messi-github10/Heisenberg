#include <Utiles/Performance/Benchmark.hpp>
#include <Utiles/Performance/IPerformance.hpp>
#include <gtest/gtest.h>

TEST(Performance, BenchmarkWithoutRecording) {
    ASSERT_FALSE(Performance::active());
    Performance::BenchmarkTimer timer;
    const auto before = Performance::processMetrics();
    ASSERT_TRUE(before);
    EXPECT_GT(before->peakWorkingSetBytes, 0u);
    EXPECT_GT(before->handles, 0u);

    const auto elapsed = timer.elapsedUs();
    EXPECT_GE(timer.lapUs(), elapsed);
    const auto after = Performance::processMetrics();
    ASSERT_TRUE(after);
    EXPECT_GE(after->cpuMs, before->cpuMs);
    EXPECT_GE(after->peakWorkingSetBytes, before->peakWorkingSetBytes);
    EXPECT_FALSE(Performance::localVideoBytes(nullptr));
    EXPECT_FALSE(Performance::active());
}
