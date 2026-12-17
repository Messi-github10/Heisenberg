#pragma once
#include <functional>
#include <exception>

namespace heisenberg::RenderHardwareInterface {

struct CallbackHandler {
    std::function<void(std::function<void()>)> post;
    std::function<void(std::exception_ptr)> complete;
};

} // namespace heisenberg::RenderHardwareInterface
