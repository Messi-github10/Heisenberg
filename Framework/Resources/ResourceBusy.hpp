#pragma once

#include <stdexcept>

namespace heisenberg::resource {
struct ResourceBusy : std::runtime_error {
    using std::runtime_error::runtime_error;
};
} // namespace heisenberg::resource
