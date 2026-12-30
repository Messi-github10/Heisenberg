#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

struct ID3D11Device;

namespace Performance {

// Synchronous measurements for benchmarks, independent of a Tracy recording.
class BenchmarkTimer {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start;

public:
    explicit BenchmarkTimer(Clock::time_point origin = Clock::now()) : start(origin) {}

    std::int64_t elapsedUs() const {
        return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    }

    // Consecutive intervals share one boundary, e.g. video delivery and audio mixing.
    std::int64_t lapUs() {
        const auto end = Clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(end - start);
        start = end;
        return elapsed.count();
    }
};

struct ProcessMetrics {
    double cpuMs;
    std::uint64_t peakWorkingSetBytes;
    std::uint64_t privateBytes;
    std::uint32_t handles;
};

std::optional<ProcessMetrics> processMetrics();
std::optional<std::uint64_t> localVideoBytes(ID3D11Device* device);

} // namespace Performance
