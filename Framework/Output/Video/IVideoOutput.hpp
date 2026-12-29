#pragma once

#include <Resources/ResourceTypes.hpp>
#include "Monitor.hpp"

namespace heisenberg::renderer {
class RenderedFrame;
}

namespace heisenberg::output {
// Attach, present, resize and detach on the same render worker.
// The caller owns the native window and detaches before destroying it.
class IVideoOutput {
  public:
    virtual ~IVideoOutput() = default;
    virtual bool attachSurface(
        void* window,
        int width,
        int height,
        resource::DeviceKey device,
        std::string* error = nullptr
    ) = 0;
    virtual void detachSurface() = 0;
    virtual bool hasSurface() const = 0;
    virtual void resize(int width, int height) = 0;

    virtual bool refreshMonitor(MonitorMode) {
        return false;
    }

    virtual std::string monitorStatus() const {
        return {};
    }

    virtual bool present(const renderer::RenderedFrame&) = 0;
};
} // namespace heisenberg::output
