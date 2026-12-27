//
// Created by NiceFold on 2026/6/21.
//

#pragma once

#include <cstdint>
#include <vector>
#include <algorithm>
#include <stdexcept>
#include <climits>
extern "C" {
#include <libavcodec/defs.h>
}

namespace heisenberg {

struct PacketSideData {
    int type = 0;
    std::vector<uint8_t> data;
};

class Packet {
  public:
    Packet() = default;
    ~Packet() = default;

    explicit Packet(size_t size) {
        resize(size);
    }

    Packet(const Packet&) = default;
    Packet& operator=(const Packet&) = default;

    Packet(Packet&&) noexcept = default;
    Packet& operator=(Packet&&) noexcept = default;

    uint8_t* data() {
        return data_.data();
    }

    const uint8_t* data() const {
        return data_.data();
    }

    int size() const {
        return data_.empty() ? 0 : static_cast<int>(data_.size() - AV_INPUT_BUFFER_PADDING_SIZE);
    }

    bool empty() const {
        return data_.empty();
    }

    void resize(size_t n) {
        if (!n) {
            return clear();
        }
        if (n > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE) {
            throw std::length_error("Packet too large");
        }
        data_.resize(n + AV_INPUT_BUFFER_PADDING_SIZE);
        // FFmpeg bitstream readers may read beyond the logical payload.
        std::fill_n(data_.data() + n, AV_INPUT_BUFFER_PADDING_SIZE, uint8_t{});
    }

    void reserve(size_t n) {
        if (n > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE) {
            throw std::length_error("Packet too large");
        }
        data_.reserve(n + AV_INPUT_BUFFER_PADDING_SIZE);
    }

    void clear() {
        data_.clear();
    }

    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    int timeBaseNum = 0;
    int timeBaseDen = 1;
    bool hasPts = false;
    bool hasDts = false;
    int streamIndex = -1;
    bool keyframe = false;
    bool corrupt = false;
    int64_t filePos = -1;
    std::vector<PacketSideData> sideData;

  private:
    std::vector<uint8_t> data_;
};

} // namespace heisenberg
