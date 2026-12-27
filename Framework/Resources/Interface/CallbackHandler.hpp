#pragma once

#include <functional>
#include <exception>

namespace heisenberg::RenderHardwareInterface {

struct CallbackHandler {
    std::function<void(std::function<void()>)> post;
    std::function<void(std::exception_ptr)> complete;
    // Optional nonblocking observer on the driver thread, before the GPU wait.
    std::function<void()> submitted;
};

} // namespace heisenberg::RenderHardwareInterface
