#pragma once

#include "Audio/IAudioOutput.hpp"
#include "Video/IVideoOutput.hpp"

#include <vector>

namespace heisenberg::output {
// Each player owns independent outputs. Enumeration never starts playback.
class OutputSystem {
  public:
    static std::unique_ptr<IAudioOutput> createAudioOutput();
    static std::unique_ptr<IVideoOutput> createVideoOutput();
    static std::vector<AudioDeviceInfo> audioDevices();
    static std::vector<DisplayInfo> displays();
};
} // namespace heisenberg::output
