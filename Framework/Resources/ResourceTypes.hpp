#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace heisenberg::resource {
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
using DeviceId = uint64_t;
enum class Api { D3D11, Vulkan };

struct DeviceKey {
    DeviceId id{};
    Api api{};
    uint64_t generation{};
    auto operator<=>(const DeviceKey&) const = default;
};
enum class Error {
    None,
    Closed,
    Cancelled,
    Timeout,
    WouldBlock,
    RequestTooLarge,
    InvalidRequest,
    DeviceMissing,
    DeviceAmbiguous,
    DeviceLost,
    Unsupported,
    NoTransferPath,
    CreationFailed
};

struct Request {
    std::string task;
    Deadline deadline{}; // zero means nonblocking
    std::stop_token stop;
    bool optional = false;
};

template <class T> struct Result {
    T value{};
    Error error{};
    std::string detail;

    explicit operator bool() const {
        return error == Error::None;
    }
};
} // namespace heisenberg::resource
