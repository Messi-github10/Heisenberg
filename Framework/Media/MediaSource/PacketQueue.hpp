#pragma once

#include <Common/MediaFrame.hpp>
#include <Common/Packet.hpp>

#include <atomic>
#include <algorithm>
#include <deque>

namespace heisenberg::media_source {

// Account for one read in flight before touching the demuxer. Retained packets
// keep the actual payload charge until consumed or invalidated by a seek.
class PacketQueue {
  public:
    static constexpr size_t maxPacket = 16 * 1024 * 1024;
    static constexpr size_t maxBytes = 2 * maxPacket;
    static constexpr size_t globalLimit = 8 * maxBytes;

    ~PacketQueue() {
        clear();
    }

    PacketQueue() = default;
    PacketQueue(const PacketQueue&) = delete;
    PacketQueue& operator=(const PacketQueue&) = delete;

    void limitPackets(size_t count) {
        maxPackets_ = std::clamp<size_t>(count, 1, 1024);
    }

    bool reserveRead() {
        if (reserved_ || bytes_ > maxBytes - maxPacket || images_.size() >= maxPackets_ ||
            audio_.size() >= maxPackets_) {
            return false;
        }
        auto total = total_.load();
        do {
            if (total > globalLimit - maxPacket) {
                return false;
            }
        } while (!total_.compare_exchange_weak(total, total + maxPacket));
        reserved_ = maxPacket;
        return true;
    }

    // A parked prefetch retains only its actual packet, not the worst
    // case budget used while FFmpeg was still reading.
    void settleRead(const MediaFrame& packet) {
        const size_t retained = payload(packet);
        if (retained > reserved_) {
            return;
        }
        total_ -= reserved_ - retained;
        reserved_ = retained;
    }

    void releaseRead() {
        if (reserved_) {
            total_ -= reserved_;
        }
        reserved_ = 0;
    }

    static size_t payload(const MediaFrame& frame) {
        const auto& packet = std::get<PacketPtr>(frame.payload);
        size_t bytes = packet->size();
        for (const auto& side : packet->sideData) {
            bytes += side.data.size();
        }
        return bytes;
    }

    void push(bool video, MediaFrame frame) {
        auto bytes = payload(frame);
        (video ? images_ : audio_).push_back(std::move(frame));
        bytes_ += bytes;
        reserved_ -= bytes;
        releaseRead();
    }

    MediaFrame pop(bool video, uint64_t generation) {
        auto& packets = video ? images_ : audio_;
        if (packets.empty()) {
            return {};
        }
        auto frame = std::move(packets.front());
        packets.pop_front();
        const auto size = payload(frame);
        bytes_ -= size;
        total_ -= size;
        frame.metadata.generation = generation;
        return frame;
    }

    bool aboveLowWater() const {
        return bytes_ > maxBytes / 4 || images_.size() > maxPackets_ / 2 || audio_.size() > maxPackets_ / 2;
    }

    size_t bytes() const {
        return bytes_;
    }

    static size_t totalBytes() {
        return total_.load();
    }

    void clear() {
        images_.clear();
        audio_.clear();
        total_ -= bytes_ + reserved_;
        bytes_ = reserved_ = 0;
    }

  private:
    inline static std::atomic<size_t> total_{0};
    std::deque<MediaFrame> images_, audio_;
    size_t bytes_ = 0, reserved_ = 0, maxPackets_ = 1024;
};

} // namespace heisenberg::media_source
