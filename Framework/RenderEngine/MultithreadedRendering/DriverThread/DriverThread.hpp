#pragma once

#include "FrameSubmission.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>

namespace heisenberg::MultithreadedRendering {

class DriverThread {
  public:
    explicit DriverThread(hw::DriverConfig config) : api_(config) {}

    ThreadEntry entry() {
        return api_.entry();
    }

    void waitReady() {
        api_.waitReady();
    }

    hw::DriverApi& api() {
        return api_;
    }

    void close() {
        api_.close();
    }

    using Post = std::function<void(std::function<void()>)>;
    using Progress = std::function<void(FrameId, size_t, BatchState, Clock::time_point, std::exception_ptr)>;
    FrameSubmission publish(FrameId, size_t sequence, bool last, const Post&, const Progress&);

  private:
    hw::DriverApi api_;
};

} // namespace heisenberg::MultithreadedRendering
