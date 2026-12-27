//
// Created by NiceFold on 2026/6/30.
//

#pragma once

#include <memory>

struct AVFrame;

namespace heisenberg {

class Packet;
class Stream;

namespace decoder {

enum class DecoderBackend { Software, D3D11 };

class IDecoder {
  public:
    virtual ~IDecoder() = default;

    virtual int open(const Stream& stream) = 0;

    virtual void close() = 0;

    virtual bool isOpen() const = 0;

    virtual int sendPacket(std::shared_ptr<const Packet> packet) = 0;

    virtual std::shared_ptr<AVFrame> receiveFrame() = 0;

    // Optional, scoped to a packet including any EAGAIN resubmissions.
    virtual bool discardNonReference(bool enabled) {
        return false;
    }

    virtual bool drained() const = 0;
    virtual void flush() = 0;

    // Sticky fatal FFmpeg error since open/flush. EAGAIN and EOF are not
    // errors. Consumers must check after a null receiveFrame(), not infer EOF.
    virtual int lastError() const {
        return 0;
    }

    virtual DecoderBackend backend() const = 0;

    virtual bool isHardware() const = 0;

    virtual int outputPixelFormat() const = 0;
};

} // namespace decoder
} // namespace heisenberg
