#pragma once

#include "IVideoOutput.hpp"

#include <memory>

namespace heisenberg::output {
class VideoOutput final : public IVideoOutput {
  public:
    VideoOutput();
    ~VideoOutput() override;
    bool attachSurface(void*, int, int, resource::DeviceKey, std::string* error = nullptr) override;
    void detachSurface() override;
    bool hasSurface() const override;
    void resize(int, int) override;
    bool refreshMonitor(MonitorMode) override;
    std::string monitorStatus() const override;
    bool present(const renderer::RenderedFrame&) override;

  private:
    struct Surface;
    std::unique_ptr<Surface> surface_;
};
} // namespace heisenberg::output
