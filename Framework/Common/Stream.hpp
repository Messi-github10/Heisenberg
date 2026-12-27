//
// Created by NiceFold on 2026/6/21.
//

#pragma once

#include <cstdint>
#include <string>

#include "Codec.hpp"

namespace heisenberg {

class Stream {
  public:
    enum Type { VIDEO, AUDIO };

    // INT64_MIN is FFmpeg's missing timestamp sentinel.
    static bool canNormalize(int64_t timestamp, int64_t origin) {
        if (timestamp == INT64_MIN || origin == INT64_MIN) {
            return false;
        }
        return origin >= 0 ? timestamp > INT64_MIN + origin : timestamp <= INT64_MAX + origin;
    }

    bool isVideo() const {
        return type == VIDEO;
    }

    bool isAudio() const {
        return type == AUDIO;
    }

    int index = -1;
    int demuxerId = -1;
    int64_t startTime = 0;
    int64_t originTime = 0;
    bool originKnown = false;
    int64_t duration = 0;
    bool durationKnown = false;
    bool attachedPicture = false;
    Type type = VIDEO;

    CodecParams codec;

    std::string language;
    std::string title;

    bool isDefault = false;
    bool isForced = false;
};

} // namespace heisenberg
