#pragma once

#include "IAudioOutput.hpp"

namespace heisenberg::output {
class AudioDevice final : public IAudioOutput {
  public:
    AudioDevice();
    ~AudioDevice() override;
    bool initialize(const AudioSpec&, AudioCallback, std::shared_ptr<const AudioEndpoint> = {}) override;
    bool start() override;
    bool stop() override;
    bool isPlaying() const override;
    void setVolume(float) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::output
