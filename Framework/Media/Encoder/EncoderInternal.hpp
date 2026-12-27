#pragma once

#include "Encoding.hpp"

#include <cerrno>
#include <functional>
#include <limits>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
}

namespace heisenberg::encoding_detail {
inline void check(
    int result,
    const char* operation,
    NativeOperation nativeOperation = NativeOperation::Unknown,
    InputAcceptance inputAcceptance = InputAcceptance::NotApplicable
) {
    if (result >= 0) {
        return;
    }
    char error[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(result, error, sizeof(error));
    throw EncodingError(std::string(operation) + ": " + error, result, nativeOperation, inputAcceptance);
}

inline void require(bool condition, const char* message) {
    if (!condition) {
        throw std::invalid_argument(message);
    }
}

inline void timeBase(AVRational value) {
    require(value.num > 0 && value.den > 0, "timebase must be positive");
}

struct CodecDeleter {
    void operator()(AVCodecContext* p) const {
        avcodec_free_context(&p);
    }
};

struct FrameDeleter {
    void operator()(AVFrame* p) const {
        av_frame_free(&p);
    }
};

struct PacketDeleter {
    void operator()(AVPacket* p) const {
        av_packet_free(&p);
    }
};

using CodecPtr = std::unique_ptr<AVCodecContext, CodecDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;

inline FramePtr frame() {
    FramePtr p(av_frame_alloc());
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}

inline PacketPtr packet() {
    PacketPtr p(av_packet_alloc());
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}

// Always empty receive queue after a send, including EAGAIN retries. Codec
// contracts forbid both send and receive returning EAGAIN without progress.
struct CodecIo {
    std::function<int(AVCodecContext*, const AVFrame*)> sendFrame;
    std::function<int(AVCodecContext*, AVPacket*)> receivePacket;
};

inline CodecIo ffmpegCodecIo() {
    return {avcodec_send_frame, avcodec_receive_packet};
}

template <class Consumer>
void send(AVCodecContext* context, const AVFrame* input, Consumer&& consume, CodecIo io = ffmpegCodecIo()) {
    require(
        static_cast<bool>(io.sendFrame) && static_cast<bool>(io.receivePacket),
        "encoder I/O adapter is incomplete"
    );
    const bool draining = input == nullptr;
    const NativeOperation sendOperation = draining ? NativeOperation::Drain : NativeOperation::SendFrame;
    const InputAcceptance notAccepted =
        draining ? InputAcceptance::NotApplicable : InputAcceptance::NotAccepted;
    bool inputAccepted = draining;
    auto acceptance = [&]() {
        return input ? (inputAccepted ? InputAcceptance::Accepted : InputAcceptance::NotAccepted)
                     : InputAcceptance::NotApplicable;
    };
    auto p = packet();
    auto receive = [&](bool allowEof) {
        int count = 0;
        for (;;) {
            const int result = io.receivePacket(context, p.get());
            if (result == AVERROR(EAGAIN)) {
                return std::pair<int, int>{result, count};
            }
            if (result == AVERROR_EOF) {
                if (!allowEof) {
                    throw EncodingError(
                        "encoder returned unexpected EOF before drain", result,
                        NativeOperation::ReceivePacket, acceptance()
                    );
                }
                return std::pair<int, int>{result, count};
            }
            check(result, "avcodec_receive_packet", NativeOperation::ReceivePacket, acceptance());
            consume(*p);
            av_packet_unref(p.get());
            ++count;
        }
    };
    for (;;) {
        const int result = io.sendFrame(context, input);
        if (result == 0) {
            inputAccepted = true;
            break;
        }
        if (result == AVERROR_EOF) {
            if (!draining) {
                throw EncodingError(
                    "encoder rejected non-drain input with EOF", result, sendOperation, notAccepted
                );
            }
            // A previously initiated drain is already at EOF. Confirm the
            // receive side before returning; no input is resent in this path.
            const auto end = receive(true);
            if (end.first != AVERROR_EOF) {
                throw EncodingError(
                    "encoder drain did not reach EOF", 0, NativeOperation::Drain,
                    InputAcceptance::NotApplicable
                );
            }
            return;
        }
        if (result != AVERROR(EAGAIN)) {
            check(
                result, "avcodec_send_frame", sendOperation,
                draining ? InputAcceptance::NotApplicable : InputAcceptance::Unknown
            );
        }
        const auto progress = receive(draining);
        if (progress.first == AVERROR_EOF) {
            if (draining) {
                return;
            }
            throw EncodingError("encoder send/receive made no progress", 0, sendOperation, notAccepted);
        }
        if (progress.second == 0) {
            throw EncodingError("encoder send/receive made no progress", 0, sendOperation, notAccepted);
        }
    }
    const auto end = receive(draining);
    if (draining && end.first != AVERROR_EOF) {
        throw EncodingError(
            "encoder drain did not reach EOF", 0, NativeOperation::Drain, InputAcceptance::NotApplicable
        );
    }
}
} // namespace heisenberg::encoding_detail
