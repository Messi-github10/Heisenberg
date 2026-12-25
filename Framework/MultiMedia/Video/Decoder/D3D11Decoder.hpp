//
// Created by NiceFold on 2026/6/30.
//

#pragma once

#include <MultiMedia/Video/Decoder/IDecoder.hpp>

namespace heisenberg {
namespace resource { class DeviceLease; }
namespace decoder {

class D3D11Decoder final : public IDecoder {
public:
    static bool supports(const Stream&);
    explicit D3D11Decoder(resource::DeviceLease);
    ~D3D11Decoder() override;

    // ---- 生命周期 ----
    int open(const Stream& stream) override;
    void close() override;
    bool isOpen() const override;

    // ---- 解码 ----
    int sendPacket(std::shared_ptr<const Packet> packet) override;
    std::shared_ptr<AVFrame> receiveFrame() override;

    // ---- Seek 支持 ----
    void flush() override;
    bool drained() const override;
    int lastError() const override;

    // ---- 能力查询 ----
    DecoderBackend backend() const override;
    bool isHardware() const override;
    int outputPixelFormat() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace decoder
} // namespace heisenberg
