#include "AudioSampleCache.hpp"

#include <algorithm>

namespace heisenberg::media_source {

bool AudioSampleCache::append(std::shared_ptr<AudioFrame> frame, int64_t pinned) {
    if (!frame) {
        return true;
    }
    if (!frame->hasPosition()) {
        frame->setPosition(until == INT64_MIN ? 0 : until);
    }
    if (frame->position() > INT64_MAX - frame->samples()) {
        return false;
    }
    // Keep end positions monotonic so interval lookup is logarithmic.
    if (frame->position() + frame->samples() <= until) {
        return true;
    }
    const auto bytes = frame->capacityBytes();
    while (!canBuffer(bytes) || !charge_.grow(bytes)) {
        if (blocks_.empty()) {
            return false;
        }
        const auto& block = blocks_.front();
        const auto end = block->position() + block->samples();
        if (end > pinned) {
            return false;
        }
        discarded = std::max(discarded, end);
        charge_.release(block->capacityBytes());
        blocks_.pop_front();
    }
    until = std::max(until, frame->position() + frame->samples());
    blocks_.push_back(std::move(frame));
    return true;
}

namespace {
auto firstOverlapping(const auto& blocks, int64_t begin) {
    return std::upper_bound(blocks.begin(), blocks.end(), begin, [](int64_t t, const auto& block) {
        return t < block->position() + block->samples();
    });
}
} // namespace

int64_t AudioSampleCache::covered(int64_t begin, int64_t end) const {
    if (until <= begin) {
        return 0;
    }
    int64_t total = 0;
    for (auto it = firstOverlapping(blocks_, begin); it != blocks_.end() && begin < end; ++it) {
        const auto& block = *it;
        const auto left = std::max(begin, block->position());
        const auto right = std::min(end, block->position() + block->samples());
        if (right > left) {
            total += right - left;
            begin = right;
        }
    }
    return total;
}

AudioSlice AudioSampleCache::slice(int index, int64_t begin, int64_t end) const {
    AudioSlice result;
    result.stream = index;
    if (blocks_.empty() || until <= begin) {
        return result;
    }
    end = std::min(end, until);
    auto output = std::make_shared<AudioFrame>();
    output->setSpec(blocks_.front()->spec());
    output->setPosition(begin);
    output->setSamples(static_cast<int>(end - begin), true);
    output->clear();
    auto cursor = begin;
    auto first = firstOverlapping(blocks_, begin);
    for (auto it = first; it != blocks_.end(); ++it) {
        const auto& block = *it;
        const auto start = std::max(cursor, block->position());
        const auto stop = std::min(end, block->position() + block->samples());
        if (start >= stop) {
            continue;
        }
        for (int c = 0; c < output->spec().channels; ++c) {
            std::copy_n(
                block->channelRo(c) + (start - block->position()), stop - start,
                output->channelRw(c) + (start - begin)
            );
        }
        if (!result.valid.empty() && cursor == start) {
            result.valid.back().second = stop;
        } else {
            result.valid.emplace_back(start, stop);
        }
        cursor = stop;
        if (cursor == end) {
            break;
        }
    }
    result.pcm = std::move(output);
    return result;
}

} // namespace heisenberg::media_source
