#pragma once

#include <memory>
#include <string>

namespace heisenberg::output {
// Opaque endpoint token from the current enumeration. Empty selects the system default.
struct AudioEndpoint;

struct AudioDeviceInfo {
    std::string name;
    bool isDefault{};
    std::shared_ptr<const AudioEndpoint> endpoint;
};

struct DisplayInfo {
    std::wstring name;
    int x{}, y{}, width{}, height{};
    unsigned refreshHz{};
    bool primary{};
};
} // namespace heisenberg::output
