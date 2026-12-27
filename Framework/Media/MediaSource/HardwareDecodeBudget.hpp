#pragma once

#include <cstdint>

struct AVHWFramesContext;
struct AVFrame;

namespace heisenberg::media_source {

// Process-wide for the shared D3D11 device. A pool reservation follows FFmpeg's
// frame context, including references kept alive by downstream consumers.
class HardwareDecodeBudget {
  public:
    struct Usage {
        uint64_t pools = 0, reservedBytes = 0, surfaces = 0;
    };

    static Usage usage();
    static bool reserve(AVHWFramesContext& pool, uint64_t byteLimit, uint64_t adapter = 0);
    static bool retain(AVFrame& frame);
};

} // namespace heisenberg::media_source
