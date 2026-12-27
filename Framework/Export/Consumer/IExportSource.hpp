#pragma once
#include <Common/AudioFrame.hpp>
#include <RenderEngine/RenderedFrame.hpp>
#include <memory>
#include <string>
#include <functional>

struct AVFrame;
namespace heisenberg {
class IExportSource {
public:
    virtual ~IExportSource() = default;
    using CpuTicket = std::function<std::shared_ptr<const AVFrame>()>;
    virtual renderer::RenderedFrame videoFrame(int64_t projectFrame) = 0;
    virtual CpuTicket download(const renderer::RenderedFrame&) = 0;
    virtual std::shared_ptr<const AudioFrame> audioSamples(const std::string& bus, int64_t begin, int64_t end) = 0;
};
} // namespace heisenberg
