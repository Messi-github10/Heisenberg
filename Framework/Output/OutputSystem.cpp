#include "OutputSystem.hpp"
#include "Audio/AudioDevice.hpp"
#include "Video/VideoOutput.hpp"

namespace heisenberg::output {
std::unique_ptr<IAudioOutput> OutputSystem::createAudioOutput() {
    return std::make_unique<AudioDevice>();
}

std::unique_ptr<IVideoOutput> OutputSystem::createVideoOutput() {
    return std::make_unique<VideoOutput>();
}
} // namespace heisenberg::output
