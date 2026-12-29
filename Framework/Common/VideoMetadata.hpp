#pragma once
#include "VideoSpec.hpp"

#include <array>
#include <optional>
#include <vector>
#include <cstdint>

struct AVFrame;
struct AVCodecParameters;

namespace heisenberg {
struct MasteringDisplay {
    // RGB, white point, all xy pairs in CIE 1931 coordinates.
    std::optional<std::array<double, 8>> chromaticities;
    std::optional<double> minNits, maxNits;
    std::optional<unsigned> maxCll, maxFall;
    bool operator==(const MasteringDisplay&) const = default;
};

struct StreamColor {
    VideoSpec spec;
    MasteringDisplay mastering;
    bool dolbyVision = false, hdr10Plus = false;
    int baseCompatibility = -1;
};

enum class DynamicFormat { Hdr10Plus, Vivid, DolbyRpu, DolbyMetadata };

struct DynamicPayload {
    DynamicFormat format;
    std::vector<uint8_t> data;
};

struct FrameColor {
    VideoSpec original;
    StreamColor defaults;
    MasteringDisplay mastering;
    std::vector<DynamicPayload> dynamic;
    int stream = -1;
    uint64_t generation = 0, identity = 0, sourceVersion = 0;
    int64_t sourcePts = 0;
};

StreamColor streamColor(const AVCodecParameters&);
void describePixels(VideoSpec&, const AVFrame&);
FrameColor resolveFrameColor(AVFrame&, const StreamColor&, int stream, uint64_t generation);
} // namespace heisenberg
