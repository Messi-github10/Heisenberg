#pragma once

#include "MediaSourceTypes.hpp"

#include <Common/Stream.hpp>

namespace heisenberg::media_source {

using StreamList = std::vector<AudioStreamInfo>;
StreamList describeAudio(const std::vector<Stream>& streams);
MediaResult<StreamList> resolveAudio(const StreamList&, const AudioSelection&, int outputChannels);
std::optional<StreamList> probeAudio(const std::string& path);
uint64_t localVersion(const std::string& path);

} // namespace heisenberg::media_source
