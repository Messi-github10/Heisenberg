#pragma once

#include <Export/Timing/ExportTimeline.hpp>

namespace heisenberg {
struct EncoderCandidate {
    std::string name;
    std::optional<uint64_t> adapter;
};

struct EncoderAttempt {
    EncoderCandidate candidate;
    int64_t elapsedUs;
    std::string error;
};

struct ResolvedExportTarget {
    ExportTarget settings;
    ExportTimeline timeline;
    std::string encoder;
    std::string transfer;
    int coverWidth = 0, coverHeight = 0;
    std::map<std::string, std::string> origins;
    std::vector<EncoderCandidate> candidates;
    std::optional<uint64_t> encoderLuid, renderLuid;
    std::vector<EncoderAttempt> attempts;
};

struct ResolvedExportConfiguration {
    std::vector<ResolvedExportTarget> targets;
    size_t window = 0;
    uint64_t bytesPerSlot = 0, gpuBytesPerSlot = 0;
    uint64_t audioBytes = 0, auxiliaryBytes = 0;
};
} // namespace heisenberg
