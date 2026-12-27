#pragma once

#include <Common/AudioFrame.hpp>
#include <RenderEngine/RenderedFrame.hpp>

#include <memory>
#include <string>

struct AVFrame;

namespace heisenberg {
class IExportSource {
  public:
    virtual ~IExportSource() = default;
    virtual renderer::RenderedFrame videoFrame(int64_t projectFrame) = 0;
    virtual void download(const renderer::RenderedFrame&, AVFrame& yuv) = 0;
    virtual std::shared_ptr<const AudioFrame>
    audioSamples(const std::string& bus, int64_t begin, int64_t end) = 0;
};
} // namespace heisenberg
