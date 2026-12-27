#include "VideoFrameCache.hpp"

#include <algorithm>

namespace heisenberg::media_source {
namespace {
// VideoFrame still exposes mutable native pixels. Never share those with
// software history. Decoder surfaces are excluded from the history budget.
VideoSample copyOf(VideoSample sample) {
    sample.frame = sample.frame->clone();
    if (!sample.frame || av_frame_make_writable(sample.frame->get()) < 0) {
        return {};
    }
    return sample;
}

size_t bytes(const VideoSample& sample) {
    size_t result = 0;
    for (auto* buffer : sample.frame->get()->buf) {
        if (buffer) {
            result += buffer->size;
        }
    }
    return result;
}
} // namespace

// The observed interval grows only through consecutive decoded pictures.
// Never extend the display interval of the actual key picture itself.
void VideoFrameCache::observe(const VideoSample& sample) {
    if (sample.frame->get()->flags & AV_FRAME_FLAG_KEY) {
        discontinuity();
        if (!sample.frame->get()->hw_frames_ctx && bytes(sample) <= 16 * 1024 * 1024) {
            if (auto copy = copyOf(sample); copy.frame && keyCharge_.grow(bytes(copy))) {
                key_ = std::move(copy);
            }
        }
    } else if (observedEnd_ < sample.begin || sample.begin < observedEnd_) {
        discontinuity();
    }
    observedEnd_ = sample.end;
}

void VideoFrameCache::discontinuity() {
    key_ = {};
    keyCharge_.clear();
    observedEnd_ = {};
}

VideoSample VideoFrameCache::nearbyKey(MediaTime target, double tolerance, double earliest) const {
    if (!key_.frame || target < key_.begin || !(target < observedEnd_) || key_.begin.seconds() < earliest ||
        target.seconds() - key_.begin.seconds() > tolerance) {
        return {};
    }
    auto result = copyOf(key_);
    result.approximate = !key_.covers(target);
    return result;
}

VideoFrameCache::Index::const_iterator VideoFrameCache::lookup(MediaTime target) const {
    auto it = index_.upper_bound(target);
    if (it == index_.begin()) {
        return index_.end();
    }
    --it;
    return it->second->covers(target) ? it : index_.end();
}

bool VideoFrameCache::contains(MediaTime target) const {
    return lookup(target) != index_.end();
}

VideoSample VideoFrameCache::find(MediaTime target) {
    auto it = lookup(target);
    if (it == index_.end()) {
        return {};
    }
    entries_.splice(entries_.begin(), entries_, it->second);
    return copyOf(entries_.front());
}

void VideoFrameCache::insert(const VideoSample& sample, size_t capacity) {
    if (!capacity || sample.approximate || sample.frame->get()->hw_frames_ctx || contains(sample.begin)) {
        return;
    }
    auto copy = copyOf(sample);
    if (!copy.frame) {
        return;
    }
    const size_t size = bytes(copy);
    constexpr size_t limit = 64ull << 20;
    if (size > limit) {
        return;
    }
    while (entries_.size() >= capacity || historyCharge_.size() > limit - size ||
           !historyCharge_.grow(size)) {
        if (entries_.empty()) {
            return;
        }
        const auto& old = entries_.back();
        index_.erase(old.begin);
        historyCharge_.release(bytes(old));
        entries_.pop_back();
    }
    entries_.push_front(std::move(copy));
    index_.emplace(sample.begin, entries_.begin());
}

} // namespace heisenberg::media_source
