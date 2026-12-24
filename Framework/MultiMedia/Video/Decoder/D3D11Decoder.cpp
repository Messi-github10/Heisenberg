#include <MultiMedia/Video/Decoder/D3D11Decoder.hpp>

#include <Common/Codec.hpp>
#include <MultiMedia/MediaSource/HardwareDecodeBudget.hpp>
#include <dxgi1_4.h>
#include <MultiMedia/MediaSource/DecodeBudget.hpp>
#include <Common/Packet.hpp>
#include <Common/Stream.hpp>
#include <Platform/D3D11/D3D11Context.hpp>
#include <Utiles/Logger/Logger.hpp>

#include <windows.h>
#include <d3d11.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

#include <cstring>
#include <algorithm>

namespace heisenberg::decoder {
namespace {

AVCodecID toAVCodecID(CodecParams::ID id) {
    switch (id) {
    case CodecParams::H264: return AV_CODEC_ID_H264;
    case CodecParams::HEVC: return AV_CODEC_ID_HEVC;
    case CodecParams::VP9: return AV_CODEC_ID_VP9;
    case CodecParams::AV1: return AV_CODEC_ID_AV1;
    default: return AV_CODEC_ID_NONE;
    }
}

bool supportsD3D11VA(const AVCodec* codec) {
    for (int index = 0;; ++index) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
        if (!config) break;
        if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
            config->device_type == AV_HWDEVICE_TYPE_D3D11VA)
            return true;
    }
    return false;
}

void avframeDeleter(AVFrame* frame) {
    av_frame_free(&frame);
}

struct HardwareSetup {
    uint64_t limit = 0;
    int error = 0;
};

// FFmpeg drops hw_frames_ctx before format negotiation. Reserve and attach
// the actual decoder pool here, including renegotiation on resolution changes.
AVPixelFormat selectD3D11Format(AVCodecContext* ctx, const AVPixelFormat* formats) {
    auto& setup = *static_cast<HardwareSetup*>(ctx->opaque);
    setup.error = AVERROR_EXTERNAL;
    for (auto* format = formats; format && *format != AV_PIX_FMT_NONE; ++format) {
        if (*format != AV_PIX_FMT_D3D11) continue;
        AVBufferRef* ref = nullptr;
        if (avcodec_get_hw_frames_parameters(ctx, ctx->hw_device_ctx, *format, &ref) < 0) break;
        auto* frames = reinterpret_cast<AVHWFramesContext*>(ref->data);
        if (frames->sw_format != AV_PIX_FMT_NV12 && frames->sw_format != AV_PIX_FMT_P010) {
            av_buffer_unref(&ref);
            break;
        }
        // Grow the pool toward 48 slices for frame retention, but keep the
        // single D3D11 texture array below the driver's ~4 GB resource cap.
        // An 8K P010 slice is ~100 MB, so 48 slices (~4.8 GB) cannot be
        // allocated and D3D11VA fails with E_OUTOFMEMORY.
        const uint64_t row = (static_cast<uint64_t>(frames->width) *
            (frames->sw_format == AV_PIX_FMT_P010 ? 2 : 1) + 255) & ~uint64_t{255};
        const uint64_t sliceBytes = row * ((static_cast<uint64_t>(frames->height) + 31) & ~uint64_t{31}) * 3 / 2;
        const int budgetSlices = static_cast<int>(std::min<uint64_t>((3ull << 30) / std::max<uint64_t>(sliceBytes, 1), 1024));
        frames->initial_pool_size = std::min(std::max(frames->initial_pool_size, 48),
            std::max(frames->initial_pool_size, std::max(budgetSlices, 1)));
        auto* d3d = reinterpret_cast<AVD3D11VAFramesContext*>(frames->hwctx);
        d3d->BindFlags |= D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
        if (!media_source::HardwareDecodeBudget::reserve(*frames, setup.limit)) {
            av_buffer_unref(&ref);
            setup.error = AVERROR(ENOBUFS);
            break;
        }
        if (av_hwframe_ctx_init(ref) < 0) {
            av_buffer_unref(&ref);
            break;
        }
        ctx->hw_frames_ctx = ref;
        setup.error = 0;
        return *format;
    }
    return AV_PIX_FMT_NONE;
}

} // namespace

struct D3D11Decoder::Impl {
    const AVCodec* codec = nullptr;
    AVCodecContext* ctx = nullptr;
    AVBufferRef* hwDeviceCtx = nullptr;
    HardwareSetup setup;
    media_source::Reservation<media_source::Resource::HardwareSessions> instance;
    bool open = false;
    int pixelFormat = AV_PIX_FMT_NONE;
    int64_t startTime = 0;

    bool drained = false;
    int lastError = 0;
    int record(int result) {
        if (setup.error) return lastError = setup.error;
        if (result < 0 && result != AVERROR(EAGAIN) && result != AVERROR_EOF) lastError = result;
        return result;
    }

    void close() {
        drained = false;
        lastError = 0;
        if (ctx) avcodec_free_context(&ctx);
        setup = {};
        if (hwDeviceCtx) av_buffer_unref(&hwDeviceCtx);
        instance.clear();
        codec = nullptr;
        open = false;
        pixelFormat = AV_PIX_FMT_NONE;
        startTime = 0;
    }
};

D3D11Decoder::D3D11Decoder() : impl_(std::make_unique<Impl>()) {}
D3D11Decoder::~D3D11Decoder() { impl_->close(); }

int D3D11Decoder::open(const Stream& stream) {
    impl_->close();
    const AVCodecID codecId = toAVCodecID(stream.codec.codecId);
    if (codecId == AV_CODEC_ID_NONE) return -1;
    auto pinned = renderer::D3D11Context::instance().acquireDevice();
    auto* device = pinned.get();
    if (!device) return -2;

    // avcodec_find_decoder() returns the first registered decoder for the
    // codec, which may be software-only (e.g. libdav1d/libvpx for AV1/VP9).
    // Prefer the first decoder that can actually run on D3D11VA.
    {
        const AVCodec* fallback = nullptr;
        void* opaque = nullptr;
        while (const AVCodec* codec = av_codec_iterate(&opaque)) {
            if (codec->id != codecId || !av_codec_is_decoder(codec)) continue;
            if (!fallback) fallback = codec;
            if (supportsD3D11VA(codec)) { impl_->codec = codec; break; }
        }
        if (!impl_->codec) impl_->codec = fallback;
    }
    if (!impl_->codec) return -3;
    if (!supportsD3D11VA(impl_->codec)) { impl_->close(); return -4; }

    if (stream.codec.width() <= 0 || stream.codec.height() <= 0 ||
        stream.codec.width() > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        stream.codec.height() > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || stream.codec.video.bitDepth > 10)
        return AVERROR(ENOSYS);
    decltype(impl_->instance) reservation;
    if (!reservation.grow(1)) return AVERROR(ENOBUFS);
    AVBufferRef* deviceRef = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!deviceRef) return -5;
    auto* deviceContext = reinterpret_cast<AVD3D11VADeviceContext*>(
        reinterpret_cast<AVHWDeviceContext*>(deviceRef->data)->hwctx);
    if (!deviceContext) {
        av_buffer_unref(&deviceRef);
        return -5;
    }
    // Supplying the device is sufficient.  FFmpeg obtains and owns the
    // immediate/video contexts during av_hwdevice_ctx_init().  Passing our
    // immediate context here is unnecessary and can expose a stale context
    // across decoder-thread initialization.
    // FFmpeg releases AVD3D11VADeviceContext::device when the AVHW device
    // context is destroyed. Retain a reference for that ownership.
    device->AddRef();
    deviceContext->device = device;
    // The decoded NV12/P010 surfaces are sampled by libplacebo for the
    // D3D11-side color conversion, so they must expose both decoder and
    // shader-resource bindings.
    deviceContext->BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    deviceContext->MiscFlags = 0;
    if (av_hwdevice_ctx_init(deviceRef) < 0) {
        av_buffer_unref(&deviceRef);
        return -6;
    }
    impl_->hwDeviceCtx = deviceRef;

    impl_->ctx = avcodec_alloc_context3(impl_->codec);
    if (!impl_->ctx) { impl_->close(); return -7; }
    impl_->ctx->width = stream.codec.width();
    impl_->ctx->height = stream.codec.height();
    impl_->ctx->pix_fmt = AV_PIX_FMT_NONE;
    impl_->ctx->thread_count = 1;
    impl_->ctx->time_base = {stream.codec.tbNum(), stream.codec.tbDen()};
    impl_->ctx->pkt_timebase = impl_->ctx->time_base;
    impl_->ctx->framerate = {stream.codec.fpsNum(), stream.codec.fpsDen()};
    impl_->startTime = stream.originKnown ? stream.originTime : stream.startTime;
    if (stream.codec.extradata() && stream.codec.extradataSize() > 0) {
        impl_->ctx->extradata = static_cast<uint8_t*>(
            av_mallocz(stream.codec.extradataSize() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!impl_->ctx->extradata) { impl_->close(); return -8; }
        std::memcpy(impl_->ctx->extradata, stream.codec.extradata(),
                    stream.codec.extradataSize());
        impl_->ctx->extradata_size = stream.codec.extradataSize();
    }

    uint64_t limit = 1024ull * 1024 * 1024;
    IDXGIDevice* dxgi = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi->GetAdapter(&adapter))) {
            IDXGIAdapter3* adapter3 = nullptr;
            if (SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&adapter3)))) {
                DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
                if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage)))
                    limit = std::min<uint64_t>(usage.Budget / 2,
                        media_source::HardwareDecodeBudget::usage().reservedBytes +
                        (usage.CurrentUsage < usage.Budget ? usage.Budget - usage.CurrentUsage : 0));
                adapter3->Release();
            }
            adapter->Release();
        }
        dxgi->Release();
    }
    impl_->setup.limit = limit;
    impl_->ctx->opaque = &impl_->setup;
    impl_->ctx->get_format = selectD3D11Format;
    impl_->ctx->hw_device_ctx = av_buffer_ref(impl_->hwDeviceCtx);
    if (!impl_->ctx->hw_device_ctx) { impl_->close(); return AVERROR(ENOMEM); }
    const int result = avcodec_open2(impl_->ctx, impl_->codec, nullptr);
    if (result < 0) {
        LOG_WARN("D3D11Decoder: open failed for {}x{} (result {}, setup error {}, surface limit {} bytes)",
                 stream.codec.width(), stream.codec.height(), result, impl_->setup.error, impl_->setup.limit);
        impl_->close();
        return result;
    }
    impl_->pixelFormat = AV_PIX_FMT_D3D11;
    impl_->instance = std::move(reservation);
    impl_->open = true;
    return 0;
}

void D3D11Decoder::close() {
    impl_->close();
}
bool D3D11Decoder::isOpen() const {
    return impl_->open;
}

int D3D11Decoder::sendPacket(std::shared_ptr<const Packet> packet) {
    if (!impl_->open) return impl_->record(AVERROR(EINVAL));
    if (!packet || packet->empty()) return impl_->record(avcodec_send_packet(impl_->ctx, nullptr));
    AVPacket avPacket{};
    avPacket.data = const_cast<uint8_t*>(packet->data());
    avPacket.size = packet->size();
    AVRational packetTimeBase{packet->timeBaseNum, packet->timeBaseDen};
    if (packetTimeBase.num <= 0 || packetTimeBase.den <= 0)
        packetTimeBase = impl_->ctx->pkt_timebase;
    avPacket.pts = packet->hasPts
        ? av_rescale_q(packet->pts, packetTimeBase, impl_->ctx->pkt_timebase)
        : AV_NOPTS_VALUE;
    avPacket.dts = packet->hasDts
        ? av_rescale_q(packet->dts, packetTimeBase, impl_->ctx->pkt_timebase)
        : AV_NOPTS_VALUE;
    avPacket.duration = av_rescale_q(packet->duration, packetTimeBase,
                                     impl_->ctx->pkt_timebase);
    avPacket.pos = packet->filePos;
    if (packet->keyframe) avPacket.flags |= AV_PKT_FLAG_KEY;
    return impl_->record(avcodec_send_packet(impl_->ctx, &avPacket));
}

std::shared_ptr<AVFrame> D3D11Decoder::receiveFrame() {
    if (!impl_->open) { impl_->record(AVERROR(EINVAL)); return nullptr; }
    AVFrame* raw = av_frame_alloc();
    if (!raw) { impl_->record(AVERROR(ENOMEM)); return nullptr; }
    const int ret = impl_->record(avcodec_receive_frame(impl_->ctx, raw));
    impl_->drained = ret == AVERROR_EOF;
    if (ret < 0) {
        av_frame_free(&raw);
        return nullptr;
    }
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(raw->data[0]);
    D3D11_TEXTURE2D_DESC desc{};
    ID3D11Device* owner = nullptr;
    if (raw->format == AV_PIX_FMT_D3D11 && texture && raw->hw_frames_ctx) {
        texture->GetDesc(&desc);
        texture->GetDevice(&owner);
    }
    auto* device = renderer::D3D11Context::instance().device();
    const bool valid = owner && owner == device && SUCCEEDED(owner->GetDeviceRemovedReason())
        && reinterpret_cast<uintptr_t>(raw->data[1]) < desc.ArraySize
        && raw->width > 0 && raw->height > 0 && raw->width <= desc.Width && raw->height <= desc.Height
        && desc.Format == (reinterpret_cast<AVHWFramesContext*>(raw->hw_frames_ctx->data)->sw_format
                            == AV_PIX_FMT_P010 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12);
    if (owner) owner->Release();
    if (!valid) {
        av_frame_free(&raw);
        impl_->record(AVERROR_EXTERNAL);
        return {};
    }
    if (!media_source::HardwareDecodeBudget::retain(*raw)) {
        av_frame_free(&raw);
        impl_->record(AVERROR(ENOBUFS));
        return {};
    }
    int64_t displayPts = raw->best_effort_timestamp;
    if (displayPts == AV_NOPTS_VALUE) displayPts = raw->pts;
    if (displayPts != AV_NOPTS_VALUE && !Stream::canNormalize(displayPts, impl_->startTime)) {
        av_frame_free(&raw);
        impl_->record(AVERROR_INVALIDDATA);
        return {};
    }
    raw->time_base = impl_->ctx->pkt_timebase;
    if (displayPts != AV_NOPTS_VALUE) raw->pts = displayPts - impl_->startTime;
    return std::shared_ptr<AVFrame>(raw, avframeDeleter);
}

bool D3D11Decoder::drained() const { return impl_->drained; }

int D3D11Decoder::lastError() const {
    return impl_->lastError;
}

void D3D11Decoder::flush() {
    impl_->drained = false;
    impl_->lastError = 0;
    if (impl_->ctx) avcodec_flush_buffers(impl_->ctx);
}

DecoderBackend D3D11Decoder::backend() const {
    return DecoderBackend::D3D11;
}
bool D3D11Decoder::isHardware() const {
    return true;
}
int D3D11Decoder::outputPixelFormat() const {
    return impl_->pixelFormat;
}

} // namespace heisenberg::decoder
