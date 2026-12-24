#include <Export/Output/StagedOutput.hpp>
#include <MultiMedia/Audio/Encoder/AudioEncoder.hpp>
#include <MultiMedia/Muxer/Muxer.hpp>
#include <MultiMedia/Video/Encoder/VideoEncoder.hpp>
#include <gtest/gtest.h>
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iterator>
#include <atomic>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
}

namespace heisenberg {
namespace {
std::filesystem::path testDirectory() {
    static std::atomic<unsigned> serial{0};
    const auto path = std::filesystem::temp_directory_path() /
                      (L"heisenberg-export-output-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                       std::to_wstring(serial++));
    std::filesystem::create_directory(path);
    return path;
}
ExportSessionConfig configFor(const std::filesystem::path& target, bool overwrite = false) {
    ExportSessionConfig config;
    ExportTarget output;
    const auto utf8 = target.u8string();
    output.outputPath.assign(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    output.overwrite = overwrite;
    config.output.targets.push_back(std::move(output));
    return config;
}
void writeStage(StagedOutput& output, const char* value) {
    DWORD written = 0;
    ASSERT_TRUE(WriteFile(static_cast<HANDLE>(output.handle()), value, static_cast<DWORD>(std::strlen(value)),
                          &written, nullptr));
    ASSERT_EQ(written, std::strlen(value));
}
}

TEST(ExportOutputTest, ExclusiveStageHandleAndHandleBasedCommit) {
    const auto directory = testDirectory();
    const auto target = directory / L"result.mp4";
    std::vector<std::string> warnings;
    auto config = configFor(target);
    {
        OutputReservation reservation(config);
        StagedOutput staged(reservation, 0, warnings);
        writeStage(staged, "new-output");
        const auto stagePath = std::filesystem::u8path(staged.path());
        HANDLE external = CreateFileW(stagePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
        EXPECT_EQ(external, INVALID_HANDLE_VALUE);
        if (external != INVALID_HANDLE_VALUE) CloseHandle(external);
        staged.commit();
    }
    EXPECT_TRUE(std::filesystem::exists(target));
    EXPECT_TRUE(warnings.empty());
    std::filesystem::remove_all(directory);
}

TEST(ExportOutputTest, NoOverwriteNeverReplacesExternalTarget) {
    const auto directory = testDirectory();
    const auto target = directory / L"result.mp4";
    { std::ofstream existing(target, std::ios::binary); existing << "original"; }
    std::vector<std::string> warnings;
    auto config = configFor(target, false);
    EXPECT_THROW({
        OutputReservation reservation(config);
        StagedOutput staged(reservation, 0, warnings);
        writeStage(staged, "new-output");
        staged.commit();
    }, std::exception);
    {
        std::ifstream input(target, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(input)), {});
        EXPECT_EQ(content, "original");
    }
    std::filesystem::remove_all(directory);
}

TEST(ExportOutputTest, TargetCreatedAfterReservationFailsClosed) {
    const auto directory = testDirectory();
    const auto target = directory / L"result.mp4";
    std::vector<std::string> warnings;
    auto config = configFor(target);
    {
        OutputReservation reservation(config);
        StagedOutput staged(reservation, 0, warnings);
        writeStage(staged, "new-output");
        { std::ofstream existing(target, std::ios::binary); existing << "external"; }
        EXPECT_THROW(staged.commit(), std::exception);
    }
    {
        std::ifstream input(target, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(input)), {});
        EXPECT_EQ(content, "external");
    }
    std::filesystem::remove_all(directory);
}

TEST(ExportOutputTest, MuxerHandleBackedOutputProducesReadableMp4) {
    const auto directory = testDirectory();
    const auto target = directory / L"muxed.mp4";
    auto config = configFor(target);
    std::vector<std::string> warnings;
    {
        OutputReservation reservation(config);
        StagedOutput staged(reservation, 0, warnings);
        Muxer muxer("mp4");
        VideoEncoderSettings settings;
        settings.width = 64;
        settings.height = 64;
        settings.frameRate = {24, 1};
        VideoEncoder video(settings);
        const int videoIndex = muxer.addStream(video.codecParameters(), video.timeBase());
        AudioEncoder audio(48000, 128000);
        const int audioIndex = muxer.addStream(audio.codecParameters(), audio.timeBase());
        muxer.open(staged.handle());
        std::vector<float> silence(static_cast<size_t>(audio.frameSize()), 0.0f);
        for (int frame = 0; frame < 24; ++frame) {
            AVFrame* rgb = av_frame_alloc();
            ASSERT_NE(rgb, nullptr);
            rgb->format = AV_PIX_FMT_RGB24;
            rgb->width = 64;
            rgb->height = 64;
            ASSERT_GE(av_frame_get_buffer(rgb, 32), 0);
            std::memset(rgb->data[0], frame, static_cast<size_t>(rgb->height) * rgb->linesize[0]);
            for (const auto& packet : video.encode(*rgb, frame)) muxer.write(packet, videoIndex);
            av_frame_free(&rgb);
            for (const auto& packet : audio.encode(silence.data(), silence.data(), audio.frameSize()))
                muxer.write(packet, audioIndex);
        }
        for (const auto& packet : audio.drain()) muxer.write(packet, audioIndex);
        for (const auto& packet : video.drain()) muxer.write(packet, videoIndex);
        muxer.setStreamDuration(audioIndex, audio.samplesSubmitted(), audio.timeBase());
        muxer.setStreamDuration(videoIndex, 24, video.timeBase());
        muxer.finish();
        staged.commit();
    }
    const auto utf8 = target.u8string();
    AVFormatContext* format = nullptr;
    const std::string path(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    ASSERT_GE(avformat_open_input(&format, path.c_str(), nullptr, nullptr), 0);
    std::unique_ptr<AVFormatContext, void (*)(AVFormatContext*)> holder(
        format, [](AVFormatContext* context) { avformat_close_input(&context); });
    ASSERT_GE(avformat_find_stream_info(format, nullptr), 0);
    EXPECT_EQ(format->nb_streams, 2u);
    EXPECT_EQ(format->streams[0]->codecpar->codec_type, AVMEDIA_TYPE_VIDEO);
    EXPECT_EQ(format->streams[1]->codecpar->codec_type, AVMEDIA_TYPE_AUDIO);
    std::error_code error;
    std::filesystem::remove_all(directory, error);
}
} // namespace heisenberg
