#pragma once

#include "MediaSourceTypes.hpp"

#include <Media/Demuxer/DemuxContext.hpp>

#include "PacketQueue.hpp"
#include "DecodeBudget.hpp"

#include <future>

namespace heisenberg::media_source {

// A shared input queues only packets belonging to the other lane.
// All operations, including interrupt installation, run under one lease.
class PacketReader {
  public:
    using ReadOperation = std::function<demuxer::DemuxContext::ReadResult(uint64_t, const std::atomic_bool&)>;

    explicit PacketReader(ReadOperation read = {}) : operation_(std::move(read)) {}

    ~PacketReader() {
        stop();
        join();
    }

    void stop() noexcept {
        stopping_.store(true);
        interruptRead_.store(true);
    }

    bool stopped() const noexcept {
        return stopping_.load() || interruptRead_.load();
    }

    Reservation<Resource::Inputs> handle;
    demuxer::DemuxContext input;

    void limitPackets(size_t count) {
        queue_.limitPackets(count);
    }

    MediaFrame takeQueued(bool video, uint64_t generation) {
        return queue_.pop(video, generation);
    }

    bool aboveLowWater() const {
        return queue_.aboveLowWater();
    }

    int seek(double seconds, int stream);

    uint64_t epoch() const {
        return epoch_;
    }

    demuxer::DemuxContext::ReadResult
    next(bool video, const SourceInfo& info, const Context& context, Statistics& stats);
    bool prefetch = false;

    bool interrupted() const {
        return interrupted_;
    }

    void join();
    void clear();

  private:
    ReadOperation operation_;
    std::atomic_bool stopping_{false};
    std::atomic_bool interruptRead_{false};
    bool interrupted_ = false;
    PacketQueue queue_;
    uint64_t epoch_ = 1;
    uint64_t pendingEpoch_ = 0;
    using Result = demuxer::DemuxContext::ReadResult;
    std::future<Result> pending_;
    std::optional<Result> ready_;
    Result read(uint64_t generation, Statistics& stats);
    Result readVideo(int stream, uint64_t generation, Statistics& stats);
    Result videoPacket(int stream, uint64_t generation, Statistics& stats);
};

struct InterruptScope {
    PacketReader& reader;

    InterruptScope(PacketReader& value, const Context& context) : reader(value) {
        reader.input.setInterrupt([this, &context] { return reader.stopped() || context.stopped(); });
    }

    ~InterruptScope() {
        reader.join();
        reader.input.setInterrupt({});
    }
};

} // namespace heisenberg::media_source
