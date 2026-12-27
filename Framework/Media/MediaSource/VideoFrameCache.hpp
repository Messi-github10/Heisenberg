#pragma once

#include "MediaSourceTypes.hpp"
#include "DecodeBudget.hpp"

#include <list>
#include <map>

namespace heisenberg::media_source {

class VideoFrameCache {
  public:
    bool contains(MediaTime target) const;
    VideoSample find(MediaTime target);
    void observe(const VideoSample& sample);
    void discontinuity();
    VideoSample nearbyKey(MediaTime target, double tolerance, double earliest) const;
    void insert(const VideoSample& sample, size_t capacity);

  private:
    std::list<VideoSample> entries_;
    using Index = std::map<MediaTime, std::list<VideoSample>::iterator>;
    Index index_;
    Index::const_iterator lookup(MediaTime) const;
    Reservation<Resource::VideoBytes> historyCharge_, keyCharge_;
    VideoSample key_;
    MediaTime observedEnd_;
};

} // namespace heisenberg::media_source
