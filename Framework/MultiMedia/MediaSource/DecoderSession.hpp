#pragma once
#include "AudioDecodeState.hpp"
#include "IMediaSource.hpp"
#include "PacketReader.hpp"
#include "VideoDecodeState.hpp"
#include <map>
#include <ResourceSystem/ResourceSystem.hpp>
#include <Platform/D3D11/D3D11Context.hpp>

namespace heisenberg::media_source {

class DecoderSession final : public IMediaSource {
public:
    using DeviceQuery = std::function<renderer::D3D11Context::Identity()>;
    explicit DecoderSession(DeviceQuery query = {})
        : device_(std::move(query)) {
        if (!device_) device_ = [this] {
            if (!lease_) lease_ = resource::applicationResources().videoDevice(resource::Api::D3D11).value;
            auto ctx = lease_.context<renderer::D3D11Context>();
            if (!ctx) return renderer::D3D11Context::Identity{};
            auto id=ctx->identity();
            if (!id.valid) resource::applicationResources().reportFailure(
                lease_.key(),ctx->removedReason(),"D3D11 decode");
            return id;
        };
    }
    MediaResult<SourceInfo> open(const SourceConfig&, const Context&) override;
    const SourceInfo& info() const override { return info_; }
    SourceState state() const override;
    const Statistics& statistics() const override { return stats_; }
    MediaResult<VideoSample> videoFrame(MediaTime, const Context&) override;
    MediaResult<AudioSamples> audioSamples(int64_t, int64_t, const Context&) override;
    bool covers(MediaTime) const override;
    void releasePicture() override;
    void reset() override;
    void close() override;

private:
    std::unique_ptr<PacketReader> openReader(const Context&);
    PacketReader& reader(bool video, const Context&);
    const Stream& stream(int index) const;
    void openVideo(const Context&);
    MediaFrame nextPacket(PacketReader&, bool video, const Context&);
    bool relievePressure(PacketReader&, bool video, const Context&);
    std::shared_ptr<VideoFrame> receiveVideo(const Context&);
    std::shared_ptr<VideoFrame> pullVideo(PacketReader&, const Context&);
    struct Recovery;
    VideoSample select(PacketReader&, MediaTime, const Context&, Recovery&,
                       std::optional<double> retryAt = {});
    void openAudio();
    bool positionAudio(PacketReader&, int64_t begin, bool rewind, const Context&);
    AudioSamples readAudio(int64_t begin, int64_t end, const Context&, bool fromOrigin);
    void feedAudio(AudioDecodeState&, const MediaFrame&, int64_t, const Context&);
    void invalidate(bool video);

    uint64_t observedVersion_ = 0;
    resource::DeviceLease lease_;
    DeviceQuery device_;
    Reservation<Resource::Sessions> session_;
    SourceConfig config_;
    SourceInfo info_;
    Statistics stats_;
    std::vector<Stream> streams_;
    std::unique_ptr<PacketReader> initial_, videoInput_, audioInput_;
    VideoDecodeState video_;
    std::map<int, AudioDecodeState> audio_;
    bool videoInvalid_ = false, audioInvalid_ = false;
};

} // namespace heisenberg::media_source
