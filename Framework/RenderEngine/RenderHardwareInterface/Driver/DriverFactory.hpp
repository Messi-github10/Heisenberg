#pragma once

#include "DriverBase.hpp"

#include <memory>

namespace heisenberg::RenderHardwareInterface {

struct DriverConfig {
    bool enableValidation = false;
    size_t commandCapacity = 4096;
};

std::unique_ptr<DriverBase> createDriver(const DriverConfig& config = {});

} // namespace heisenberg::RenderHardwareInterface
