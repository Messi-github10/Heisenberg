#pragma once

#include "IDecoder.hpp"

#include <Resources/Device/DeviceManager.hpp>

namespace heisenberg::decoder {

struct DecoderConfig {
    DecoderBackend preferred = DecoderBackend::Software;
    resource::DeviceLease device;
};

// Constructs exactly one backend. Recovery belongs to the session.
std::unique_ptr<IDecoder> createDecoder(const DecoderConfig& config = {});

} // namespace heisenberg::decoder
