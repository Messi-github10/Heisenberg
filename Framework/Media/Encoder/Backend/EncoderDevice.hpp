#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct AVCodecContext;

namespace heisenberg::encoding_detail {
std::vector<uint64_t> encoderDevices(const std::string& implementation);
void bindEncoderDevice(AVCodecContext&, const std::string& implementation, uint64_t luid);
} // namespace heisenberg::encoding_detail
