#pragma once

#include <memory>
extern "C" {
#include <miniaudio.h>
}

namespace heisenberg::output {
// Device IDs belong to the backend that enumerated them.
struct AudioEndpoint {
    std::shared_ptr<ma_context> context;
    ma_device_id id;
};
} // namespace heisenberg::output
