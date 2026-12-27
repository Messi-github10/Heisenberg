#pragma once

#include <memory>
#include <string>
struct AVFrame;
struct AVCodecContext;

namespace heisenberg::renderer {
class RenderedFrame;

// Bound to one codec session. Each output AVBufferRef pins its allocation
// until the encoder releases the last reference, including delayed B frames.
class EncoderSurface {
  public:
    EncoderSurface(AVCodecContext&, const std::string& encoder, uint64_t adapter);
    ~EncoderSurface();
    std::shared_ptr<AVFrame> convert(const RenderedFrame&);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::renderer
