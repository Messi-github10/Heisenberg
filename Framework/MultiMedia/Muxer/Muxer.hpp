#pragma once
#include <MultiMedia/Video/Encoder/Encoding.hpp>

namespace heisenberg {

class Muxer {
public:
    // Explicit MP4 default. MOV/Matroska etc may be named where supported.
    explicit Muxer(const std::string& format = "mp4");
    ~Muxer();
    Muxer(const Muxer&) = delete;
    Muxer& operator=(const Muxer&) = delete;
    // Before open only; deep copy parameters. Returns stable stream index.
    int addStream(const CodecParameters& parameters, AVRational timeBase);
    int addCover(int width, int height);
    void writeCover(int stream, const std::vector<uint8_t>& jpeg);
    int addTimedText(AVRational timeBase);
    void writeTimedText(int stream, const std::string& text, int64_t begin, int64_t end, AVRational timeBase);
    void setMetadata(const std::string& key, const std::string& value, int stream = -1);
    void setDefault(int stream, bool enabled);
    void open(const std::string& path); // UTF-8, writes header; single-use
    // Uses caller-owned, seekable native output handle (Windows HANDLE). The
    // handle remains open and owned by the caller until after finish/abort.
    void open(void* outputHandle);
    // Copies packet, rescaling from packet.timeBase to actual post-header
    // stream timebase. Preserves negative PTS/DTS and all packet side data.
    // Caller owns the packet and may destroy/reuse it immediately afterward.
    void write(const EncodedPacket& packet, int stream);
    AVRational streamTimeBase(int stream) const;
    // Optional exact presentation duration (e.g. AudioEncoder::samplesSubmitted
    // in {1,48000}). Call before finish; excludes priming and tail padding.
    void setStreamDuration(int stream, int64_t duration, AVRational timeBase);
    // Explicit trailer + IO flush + close, with errors reported. Idempotent on
    // success. Destructor only cleans up; it never silently writes a trailer.
    void finish();
    // Abandons output without writing a trailer; safe to call repeatedly.
    // Best-effort close failures are appended to diagnostics.
    void abort(std::vector<std::string>& diagnostics) noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg
