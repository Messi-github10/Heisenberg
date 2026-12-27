#pragma once

#include <vector>
#include <string>
#include <cstdint>

namespace heisenberg {

// Stable identities for a particular version of a probed file.
struct AudioStreamInfo {
    int index = -1, rate = 0, channels = 0, codec = 0;
    uint64_t mask = 0;
    bool preferred = false, decodable = false;
    std::string language, title;
    bool operator==(const AudioStreamInfo&) const = default;
};

struct AudioRoute {
    // Logical input channel after concatenating selected streams in order.
    int input = 0, output = 0;
    float gain = 1.0f;
    bool operator==(const AudioRoute&) const = default;
};

// Ordinals count only audio streams. Absolute indices count every container stream.
struct AudioSelection {
    enum class Mode { Automatic, First, Disabled, Absolute, Ordinal, All };
    Mode mode = Mode::Automatic;
    std::vector<int> indices;
    std::vector<AudioRoute> routes;
    bool operator==(const AudioSelection&) const = default;
};

} // namespace heisenberg
