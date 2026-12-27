#pragma once

#include "MediaSourceTypes.hpp"

#include <deque>

#include "DecodeBudget.hpp"

namespace heisenberg::media_source {

class AudioSampleCache {
  public:
    bool append(std::shared_ptr<AudioFrame> frame, int64_t pinned);
    AudioSlice slice(int index, int64_t begin, int64_t end) const;
    int64_t covered(int64_t begin, int64_t end) const;

    bool canBuffer(size_t bytes) const {
        return bytes <= limit - charge_.size() && blocks_.size() < 4096;
    }

    int64_t discarded = INT64_MIN;
    int64_t until = INT64_MIN;

  private:
    std::deque<std::shared_ptr<AudioFrame>> blocks_;
    static constexpr size_t limit = 8 * 1024 * 1024;
    Reservation<Resource::AudioBytes> charge_;
};

} // namespace heisenberg::media_source
