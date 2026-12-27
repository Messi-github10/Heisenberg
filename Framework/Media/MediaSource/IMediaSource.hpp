#pragma once

#include "MediaSourceTypes.hpp"

namespace heisenberg::media_source {

class IMediaSource {
  public:
    virtual ~IMediaSource() = default;
    virtual MediaResult<SourceInfo> open(const SourceConfig&, const Context& = {}) = 0;
    virtual const SourceInfo& info() const = 0;
    virtual SourceState state() const = 0;
    virtual const Statistics& statistics() const = 0;
    virtual MediaResult<VideoSample> videoFrame(MediaTime, const Context& = {}) = 0;
    virtual MediaResult<AudioSamples> audioSamples(int64_t begin, int64_t end, const Context& = {}) = 0;
    virtual bool covers(MediaTime) const = 0;
    virtual void releasePicture() = 0;
    virtual void reset() = 0;
    virtual void close() = 0;
};

} // namespace heisenberg::media_source
