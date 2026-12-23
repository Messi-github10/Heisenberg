#pragma once
#include "IDecoder.hpp"

namespace heisenberg::decoder {

struct DecoderConfig {
    DecoderBackend preferred = DecoderBackend::Software;
};

// Constructs exactly one backend. Recovery belongs to the session.
std::unique_ptr<IDecoder> createDecoder(const DecoderConfig& config = {});

} // namespace heisenberg::decoder
