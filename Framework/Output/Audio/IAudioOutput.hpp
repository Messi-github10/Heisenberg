#pragma once

#include <Common/AudioSpec.hpp>
#include <Output/Common/OutputTypes.hpp>

#include <cstdint>
#include <functional>

namespace heisenberg::output {
class IAudioOutput {
  public:
    using AudioCallback = std::function<void(float* output, uint32_t frameCount)>;
    virtual ~IAudioOutput() = default;
    virtual bool
    initialize(const AudioSpec&, AudioCallback, std::shared_ptr<const AudioEndpoint> endpoint = {}) = 0;
    virtual bool start() = 0;
    virtual bool stop() = 0;
    virtual bool isPlaying() const = 0;
    virtual void setVolume(float) = 0;
};
} // namespace heisenberg::output
