#pragma once

#include "DecodeBatch.hpp"

#include <Media/MediaSource/DecoderSessionPool.hpp>

namespace heisenberg {

class DecodeScheduler {
  public:
    media_source::DecoderSessionPool pool;
    void run(DecodeBatch& requests, const media_source::Context& context, bool parallel, bool preview);
};

} // namespace heisenberg
