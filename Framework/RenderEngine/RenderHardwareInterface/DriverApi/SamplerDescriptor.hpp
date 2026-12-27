#pragma once
#include <ResourceSystem/Interface/DriverEnums.hpp>
#include <compare>

namespace heisenberg::RenderHardwareInterface {

struct SamplerDescriptor {
    Filter minification = Filter::Linear, magnification = Filter::Linear, mip = Filter::Linear;
    Address address = Address::Clamp;
    auto operator<=>(const SamplerDescriptor&) const = default;
};

} // namespace heisenberg::RenderHardwareInterface
