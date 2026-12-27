#include <Resources/ResourceSystem.hpp>

#include "PacketReader.hpp"

#include <Execution/DedicatedThread/DedicatedThread.hpp>

#include <array>
#include <condition_variable>
#include <chrono>
#include <algorithm>

namespace heisenberg::media_source {
using demuxer::ReadStatus;

namespace {
using Result = demuxer::DemuxContext::ReadResult;

// The process shares two bounded I/O slots across preview and export. No
// queued work behind blocking reads, and no waiting for admission on a worker.
class InputWorker {
    std::mutex mutex_;
    std::condition_variable_any ready_;
    std::packaged_task<Result()> task_;
    DedicatedThread thread_{{[this](std::stop_token stop) {
        std::unique_lock lock(mutex_);
        while (ready_.wait(lock, stop, [this] { return task_.valid(); })) {
            auto task = std::move(task_);
            task();
        }
    }}};

  public:
    InputWorker() {
        thread_.start();
    }

    bool submit(std::packaged_task<Result()>& task) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock || task_.valid()) {
            return false;
        }
        task_ = std::move(task);
        ready_.notify_one();
        return true;
    }
};

std::future<Result> submitRead(std::packaged_task<Result()> task) {
    static std::array<InputWorker, 2> workers;
    auto result = task.get_future();
    for (auto& worker : workers) {
        if (worker.submit(task)) {
            return result;
        }
    }
    return {};
}
} // namespace

void PacketReader::join() {
    if (!pending_.valid()) {
        return;
    }
    try {
        ready_ = pending_.get();
    } catch (...) {
        ready_ = Result{ReadStatus::Failure, {}, AVERROR(ENOMEM)};
    }
    if (pendingEpoch_ != epoch_) {
        ready_.reset();
    }
    if (!ready_ || ready_->status != ReadStatus::Packet) {
        queue_.releaseRead();
    } else {
        queue_.settleRead(ready_->frame);
    }
}

PacketReader::Result PacketReader::read(uint64_t generation, Statistics& stats) {
    for (int retry = 0;; ++retry) {
        if (stopped()) {
            return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
        }
        ++stats.reads;
        auto result = operation_ ? operation_(generation, interruptRead_) : input.readResult(generation);
        if (result.status == ReadStatus::Cancelled) {
            interrupted_ = true;
        }
        if (result.status == ReadStatus::Packet &&
            PacketQueue::payload(result.frame) > PacketQueue::maxPacket) {
            return {ReadStatus::Failure, {}, AVERROR(EMSGSIZE)};
        }
        if (result.status != ReadStatus::Again) {
            return result;
        }
        if (retry == 16) {
            return {ReadStatus::Failure, {}, AVERROR(EAGAIN)};
        }
        // Each retry rechecks the installed interrupt before reading.
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(4, retry + 1)));
    }
}

PacketReader::Result PacketReader::readVideo(int stream, uint64_t generation, Statistics& stats) {
    for (;;) {
        auto result = read(generation, stats);
        if (result.status != ReadStatus::Packet || result.frame.metadata.streamIndex == stream) {
            return result;
        }
    }
}

PacketReader::Result PacketReader::videoPacket(int stream, uint64_t generation, Statistics& stats) {
    if (pending_.valid()) {
        const auto start = std::chrono::steady_clock::now();
        join();
        stats.packetWaitNs +=
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
                .count();
    }
    auto result = ready_ ? std::move(*ready_) : readVideo(stream, generation, stats);
    ready_.reset();
    queue_.releaseRead();
    if (result.status == ReadStatus::Packet) {
        stats.peakPacketBytes = std::max(stats.peakPacketBytes, PacketQueue::payload(result.frame));
        result.frame.metadata.generation = generation;
        if (!resource::applicationResources().allowPrefetch() || !queue_.reserveRead()) {
            return result;
        }
        pendingEpoch_ = epoch_;
        try {
            pending_ = submitRead(std::packaged_task<Result()>([this, stream, generation, &stats] {
                return readVideo(stream, generation, stats);
            }));
        } catch (const std::system_error&) {
            // Thread creation failed. Fall back at this packet boundary.
        }
        if (pending_.valid()) {
            ++stats.prefetched;
        } else {
            queue_.releaseRead();
        }
    }
    return result;
}

void PacketReader::clear() {
    join();
    ++epoch_;
    ready_.reset();
    queue_.clear();
}

int PacketReader::seek(double seconds, int stream) {
    // The read callback must observe a seek even while the owner is joining it.
    interruptRead_.store(true);
    clear();
    interruptRead_.store(false);
    if (stopping_.load()) {
        return AVERROR_EXIT;
    }
    int code = input.seek(seconds, stream);
    interrupted_ = code < 0;
    return code;
}

demuxer::DemuxContext::ReadResult
PacketReader::next(bool video, const SourceInfo& info, const Context& context, Statistics& stats) {
    if (stopped() || context.stopped()) {
        return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
    }
    if (prefetch && video && !info.sharedInput) {
        return videoPacket(info.videoStream, context.generation, stats);
    }
    auto frame = queue_.pop(video, context.generation);
    if (frame.isData()) {
        return {ReadStatus::Packet, std::move(frame), 0};
    }
    for (;;) {
        if (info.sharedInput && !queue_.reserveRead()) {
            return {ReadStatus::Failure, {}, AVERROR(ENOBUFS)};
        }
        auto result = read(context.generation, stats);
        if (result.status != ReadStatus::Packet) {
            queue_.releaseRead();
            return result;
        }
        const int index = result.frame.metadata.streamIndex;
        const bool isVideo = index == info.videoStream;
        const bool selected =
            isVideo ||
            std::find(info.audioStreams.begin(), info.audioStreams.end(), index) != info.audioStreams.end();
        if (selected && isVideo != video && info.sharedInput) {
            queue_.push(isVideo, std::move(result.frame));
            stats.peakPacketBytes = std::max(stats.peakPacketBytes, queue_.bytes());
        } else {
            queue_.releaseRead();
            if (selected && isVideo == video) {
                return result;
            }
        }
    }
}
} // namespace heisenberg::media_source
