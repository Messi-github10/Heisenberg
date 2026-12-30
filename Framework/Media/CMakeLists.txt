target_sources(HeisenbergFramework PRIVATE
    Decoder/AudioDecoder.cpp
    Decoder/D3D11Decoder.cpp
    Decoder/DecoderContext.cpp
    Decoder/DecoderFactory.cpp
    Decoder/FFmpegAudioDecoder.cpp
    Decoder/PacketMetadata.cpp
    Decoder/SoftwareDecoder.cpp
    Demuxer/DemuxContext.cpp
    Demuxer/Demuxer.cpp
    Demuxer/DemuxerFactory.cpp
    Encoder/AudioEncoder.cpp
    Encoder/Backend/EncoderDevice.cpp
    Encoder/Encoding.cpp
    Encoder/VideoEncoder.cpp
    Frame/PooledFrame.cpp
    Graphics/GraphicSource.cpp
    MediaInfo/MediaInfoProbe.cpp
    MediaSource/AudioSampleCache.cpp
    MediaSource/AudioStreamState.cpp
    MediaSource/DecoderSession.cpp
    MediaSource/DecoderSessionPool.cpp
    MediaSource/HardwareDecodeBudget.cpp
    MediaSource/KeyframeIndex.cpp
    MediaSource/PacketReader.cpp
    MediaSource/SeekPolicy.cpp
    MediaSource/VideoFrameCache.cpp
    Muxer/Muxer.cpp
    Process/AudioMixer.cpp
    Process/AudioResampler.cpp
)

target_sources(HeisenbergRenderEngine PRIVATE
    Encoder/Backend/EncoderSurface.cpp
)
