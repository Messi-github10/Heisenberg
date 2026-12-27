#pragma once

#include <chrono>
#include <optional>
#include <cstdint>

namespace heisenberg::MultithreadedRendering {

using Clock = std::chrono::steady_clock;
using Duration = std::chrono::nanoseconds;
enum class FrameSource { Playback, Scrub, Refresh, Export, Cache };

struct FrameStatistics {
    Duration queued{}, build{}, submission{}, latency{};
    std::optional<Duration> gpu;
};

struct FrameTotals {
    uint64_t count = 0, gpuSamples = 0;
    Duration queued{}, build{}, submission{}, latency{}, gpu{};
    void add(const FrameStatistics&);
};

struct FrameStatisticsSummary {
    FrameTotals preview, exports, cache;
    void add(FrameSource, const FrameStatistics&);
};

} // namespace heisenberg::MultithreadedRendering
