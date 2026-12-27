#pragma once

#include <Resources/ResourceTypes.hpp>

#include <array>

namespace heisenberg::resource {
enum class Support { Unknown, Verified, Unsupported };
enum class Policy { Auto, Prefer, Require, Software };
enum class Transfer { None, Shared, Copy, Host, Software };

struct DeviceInfo {
    DeviceId id{};
    std::string name;
    uint32_t vendor{}, product{};
    uint64_t local{}, shared{};
    bool software{}, d3d{}, vulkan{}, matched{}, discrete{};
    std::array<uint8_t, 16> uuid{};
    uint32_t nodes{};
    Support decode{}, render{}, encode{}, toRender{}, toEncode{};
    bool operator==(const DeviceInfo&) const = default;
};

struct Devices {
    uint64_t version{};
    std::vector<DeviceInfo> items;
};

struct Role {
    Policy policy{};
    DeviceId id{};
    bool fallback{}, allowChange = true;
};

struct DeviceRequest {
    std::optional<Role> decode, render, encode;
    bool host = true;
};

struct DevicePlan {
    uint64_t version{};
    DeviceId decode{}, render{}, encode{};
    Transfer input{}, output{};
    bool needsProbe{};
};

Result<std::vector<DevicePlan>> select(const Devices&, const DeviceRequest&);
} // namespace heisenberg::resource
