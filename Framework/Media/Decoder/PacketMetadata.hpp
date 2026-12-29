#pragma once

struct AVCodecContext;
struct AVPacket;
struct AVFrame;
namespace heisenberg {
class Packet;
namespace decoder {
// FFmpeg may retain SEI state over multiple inter-predicted frames. Pin
// presence to the compressed access unit and let FFmpeg reorder it with PTS.
void trackPacketMetadata(AVCodecContext&);
int sendWithMetadata(AVCodecContext&, AVPacket&, const Packet&);
void discardStaleHints(AVFrame&);
} // namespace decoder
} // namespace heisenberg
