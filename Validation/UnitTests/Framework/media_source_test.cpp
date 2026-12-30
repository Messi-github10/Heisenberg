#include <Composition/CompositionExecutor.hpp>
#include <Media/MediaSource/MediaSourceFactory.hpp>
#include <Media/MediaSource/PacketReader.hpp>
#include <Media/MediaSource/SeekPolicy.hpp>
#include <Media/MediaSource/DecoderSessionPool.hpp>
#include <Media/MediaSource/DecoderSession.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>
#include <Media/MediaSource/HardwareDecodeBudget.hpp>
#include <Models/ProjectCodec.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <gtest/gtest.h>
extern "C" {
#include <libavutil/hwcontext.h>
}
#include <cstring>
#include <atomic>
#include <thread>
#include <chrono>
#include <future>
#include <filesystem>
#include <fstream>

using namespace heisenberg;
using namespace heisenberg::media_source;
namespace {
SourceConfig sourceConfig() {
    SourceConfig config;
    config.path = HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
    config.audio = {48000, 2, ChannelLayout::Stereo};
    return config;
}

TEST(MediaSourceTest, AudioSelectionSurvivesProjectAndPlanSnapshots) {
    ProjectFile project;
    auto& timeline = project.timelines.emplace_back();
    timeline.id = "timeline";
    timeline.fps = 30;
    project.activeTimelineId = timeline.id;
    auto& track = timeline.tracks.emplace_back();
    track.id = "track";
    for (auto mode : {AudioSelection::Mode::Automatic, AudioSelection::Mode::First,
                      AudioSelection::Mode::Disabled, AudioSelection::Mode::Ordinal,
                      AudioSelection::Mode::Absolute, AudioSelection::Mode::All}) {
        Clip clip;
        clip.mediaRef = "media";
        clip.id = "clip-" + std::to_string(track.clips.size());
        clip.startFrame = static_cast<int64_t>(track.clips.size());
        clip.audioSelection.mode = mode;
        if (mode == AudioSelection::Mode::All) clip.audioSelection.routes = {{0, 0, 1.0f}, {1, 1, 0.5f}};
        if (mode == AudioSelection::Mode::Absolute || mode == AudioSelection::Mode::Ordinal)
            clip.audioSelection.indices = {1};
        track.clips.push_back(clip);
    }
    ProjectFile restored;
    std::string error;
    ASSERT_TRUE(ProjectCodec::decode(ProjectCodec::encode(project), restored, &error)) << error;
    CompositionPlan plan;
    ASSERT_TRUE(CompositionBuilder::build(restored.timelines.at(0), MediaManifest{}, "", plan, &error)) << error;
    ASSERT_EQ(plan.tracks.at(0).clips.size(), track.clips.size());
    for (size_t i = 0; i < track.clips.size(); ++i)
        EXPECT_EQ(plan.tracks[0].clips[i].audioSelection, track.clips[i].audioSelection);
}

TEST(MediaSourceTest, LazyInputsExactIntervalsAndIndependentEofRecovery) {
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(sourceConfig()));
    EXPECT_EQ(source->info().backend, Backend::Pending);
    auto sample = source->videoFrame({31, {1, 30}});
    ASSERT_TRUE(sample) << sample.error;
    EXPECT_TRUE(sample.value.covers({24, {1, 24}}));
    EXPECT_FALSE(sample.value.covers({25, {1, 24}}));
    EXPECT_EQ(source->statistics().opens, 1u);
    EXPECT_EQ(source->statistics().audioFrames, 0u);
    EXPECT_EQ(source->info().backend, Backend::Software);
    ASSERT_TRUE(source->audioSamples(0, 48000));
    auto count = source->statistics().audioFrames;
    EXPECT_EQ(source->videoFrame({10, {1, 1}}).status, Status::End);
    ASSERT_TRUE(source->videoFrame({0, {1, 24}}, {12}));
    EXPECT_EQ(source->statistics().audioFrames, count);
    ASSERT_TRUE(source->audioSamples(0, 48000));
    EXPECT_EQ(source->statistics().audioFrames, count);
    EXPECT_EQ(source->statistics().opens, 2u);
    source->close();
    EXPECT_TRUE(sample.value.frame->get()->data[0]);
}

TEST(MediaSourceTest, VariableRateHoldsPicturesAcrossGapsAndPreservesCommonOrigin) {
    auto config = sourceConfig();
    config.path = HEISENBERG_TEST_VFR;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    for (int n = 71; n >= 0; --n) {
        auto result = source->videoFrame({n, {1, 24}});
        ASSERT_TRUE(result) << n << " " << result.error;
        const auto& start = result.value.begin;
        const auto& end = result.value.end;
        const int expected = n % 4 == 1 ? n - 1 : n;
        EXPECT_EQ(av_compare_ts(start.ticks, start.base.toAVRational(), expected, {1, 24}), 0);
        EXPECT_EQ(av_compare_ts(end.ticks, end.base.toAVRational(), expected + (expected % 4 ? 1 : 2), {1, 24}), 0);
    }
    auto audio = source->audioSamples(0, 9600);
    ASSERT_TRUE(audio) << audio.error;
    ASSERT_EQ(audio.value.size(), 1u);
    ASSERT_EQ(audio.value.front().valid.size(), 1u);
    EXPECT_EQ(audio.value.front().valid.front().first, 5760);
    EXPECT_EQ(audio.value.front().valid.front().second, 9600);
}

TEST(MediaSourceTest, SharedAndIndependentAgreeOnInterleavedRequests) {
    auto config = sourceConfig();
    auto independent = createMediaSource();
    ASSERT_TRUE(independent->open(config));
    auto shared = createMediaSource();
    config.sharedInput = true;
    ASSERT_TRUE(shared->open(config));
    for (int target : {0, 1, 31, 30, 240, 30, 299}) {
        auto a = independent->audioSamples(target * 1600, (target + 1) * 1600);
        auto b = shared->audioSamples(target * 1600, (target + 1) * 1600);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b) << b.error;
        auto left = a.value.front().pcm;
        auto right = b.value.front().pcm;
        ASSERT_TRUE(left && right);
        ASSERT_EQ(left->bytes(), right->bytes());
        EXPECT_EQ(std::memcmp(left->dataRo(), right->dataRo(), left->bytes()), 0);
        auto x = independent->videoFrame({target, {1, 30}});
        auto y = shared->videoFrame({target, {1, 30}});
        ASSERT_TRUE(x);
        ASSERT_TRUE(y) << y.error;
        EXPECT_EQ(x.value.frame->pts(), y.value.frame->pts());
    }
}

TEST(MediaSourceTest, PreservesDefaultStreamOrderDelayAndIndependentChannels) {
    auto config = sourceConfig();
    config.path = HEISENBERG_TEST_MULTIAUDIO;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    EXPECT_EQ(source->info().audioStreams, std::vector<int>{2});
    config.audioSelection = {AudioSelection::Mode::Ordinal, {1, 0}};
    ASSERT_TRUE(source->open(config));
    EXPECT_EQ(source->info().audioStreams, (std::vector<int>{2, 1}));
    config.audioSelection = {AudioSelection::Mode::All};
    ASSERT_TRUE(source->open(config));
    auto both = source->audioSamples(0, 9600);
    ASSERT_TRUE(both) << both.error;
    ASSERT_EQ(both.value.size(), 2u);
    config.audioSelection = {AudioSelection::Mode::Absolute};
    for (auto& slice : both.value) {
        ASSERT_TRUE(slice.pcm);
        ASSERT_FALSE(slice.valid.empty());
        EXPECT_EQ(slice.valid.front().first, slice.stream == 1 ? 0 : 5760);
        if (slice.stream == 2) {
            ASSERT_EQ(slice.gaps.size(), 1u);
            EXPECT_EQ(slice.gaps.front().first, 0);
            EXPECT_EQ(slice.gaps.front().second, 5760);
        } else EXPECT_TRUE(slice.gaps.empty());
        EXPECT_EQ(slice.pcm->spec().channels, 1);
        config.audioSelection.indices = {slice.stream};
        ASSERT_TRUE(source->open(config));
        auto one = source->audioSamples(0, 9600);
        ASSERT_TRUE(one);
        ASSERT_TRUE(one.value[0].pcm);
        ASSERT_EQ(one.value[0].pcm->bytes(), slice.pcm->bytes());
        EXPECT_EQ(std::memcmp(one.value[0].pcm->dataRo(), slice.pcm->dataRo(), slice.pcm->bytes()), 0);
    }
    config.audioSelection.indices = {0};
    EXPECT_EQ(source->open(config).reason, Reason::MissingStream);
}

TEST(MediaSourceTest, TruncatedAudioCannotBeReportedAsNaturalSilence) {
    namespace fs = std::filesystem;
    const fs::path original(HEISENBERG_TEST_MULTIAUDIO);
    struct TemporaryFile {
        fs::path path;
        ~TemporaryFile() { std::error_code ignored; fs::remove(path, ignored); }
    } truncated{original.parent_path() / ("partial-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".mov")};
    // Keep the faststart stream tables intact and remove half the media.
    std::vector<char> prefix(static_cast<size_t>(fs::file_size(original) / 2));
    ASSERT_TRUE(std::ifstream(original, std::ios::binary).read(prefix.data(), prefix.size()));
    ASSERT_TRUE(std::ofstream(truncated.path, std::ios::binary).write(prefix.data(), prefix.size()));
    auto config = sourceConfig();
    config.path = truncated.path.string();
    config.audioSelection = {AudioSelection::Mode::Absolute, {1}};
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    ASSERT_TRUE(source->audioSamples(0, 1024));
    auto missing = source->audioSamples(90000, 94000);
    EXPECT_EQ(missing.status, Status::Failure);
    EXPECT_TRUE(missing.reason == Reason::Read || missing.reason == Reason::Decode) << missing.error;
}

TEST(MediaSourceTest, NoHardwareOnAudioAndSingleFallbackOnUnsupportedVideo) {
    auto config = sourceConfig();
    config.path = HEISENBERG_TEST_MULTIAUDIO;
    config.hardware = true;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    ASSERT_TRUE(source->audioSamples(0, 9600));
    EXPECT_EQ(source->statistics().fallbacks, 0u);
    EXPECT_EQ(source->info().backend, Backend::Pending);
    ASSERT_TRUE(source->videoFrame({}));
    EXPECT_EQ(source->info().backend, Backend::Software);
    EXPECT_FALSE(source->info().fallback.empty());
    EXPECT_EQ(source->statistics().fallbacks, 1u);
    config.allowFallback = false;
    ASSERT_TRUE(source->open(config));
    EXPECT_EQ(source->videoFrame({}).reason, Reason::Backend);
    EXPECT_EQ(source->statistics().fallbacks, 0u);
    ASSERT_TRUE(source->audioSamples(0, 9600));
}

TEST(MediaSourceTest, EightKPoolRespectsMinimumAndAvailableBudget) {
    const auto before = HardwareDecodeBudget::usage();
    const auto check = [&](int minimum, int available, int expected) {
        AVHWFramesContext pool{};
        pool.width = 7680;
        pool.height = 4320;
        pool.sw_format = AV_PIX_FMT_P010;
        pool.initial_pool_size = minimum;
        constexpr uint64_t sliceBytes = 7680ull * 4320 * 3;
        const auto limit = before.reservedBytes + sliceBytes * available;
        const bool admitted = HardwareDecodeBudget::reserve(pool, limit);
        EXPECT_EQ(admitted, expected != 0);
        EXPECT_EQ(pool.initial_pool_size, expected ? expected : minimum);
        EXPECT_EQ(HardwareDecodeBudget::usage().reservedBytes, before.reservedBytes + sliceBytes * expected);
        if (admitted) pool.free(&pool);
        EXPECT_EQ(HardwareDecodeBudget::usage().reservedBytes, before.reservedBytes);
    };
    check(10, 32, 16);
    check(17, 32, 17);
    check(10, 12, 12);
    check(17, 16, 0);
}

TEST(MediaSourceTest, ConfirmsD3D11OnlyOnValidSurface) {
    renderer::D3D11Context::instance().createDevice();
    if (!renderer::D3D11Context::instance().device()) GTEST_SKIP() << "No D3D11 device";
    auto config = sourceConfig();
    config.hardware = true;
    config.allowFallback = false;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    auto before = HardwareDecodeBudget::usage();
    auto result = source->videoFrame({0, {1, 24}});
    ASSERT_TRUE(result) << result.error;
    EXPECT_EQ(result.value.frame->get()->format, AV_PIX_FMT_D3D11);
    EXPECT_EQ(source->info().backend, Backend::D3D11VA);
    EXPECT_EQ(source->statistics().fallbacks, 0u);
    ASSERT_TRUE(source->videoFrame({192, {1, 24}}));
    ASSERT_TRUE(source->videoFrame({24, {1, 24}}));
    auto clone = result.value.frame->clone();
    ASSERT_TRUE(clone);
    result = {};
    source->close();
    EXPECT_EQ(HardwareDecodeBudget::usage().pools, before.pools + 1);
    EXPECT_EQ(HardwareDecodeBudget::usage().surfaces, before.surfaces + 1);
    clone.reset();
    EXPECT_EQ(HardwareDecodeBudget::usage().surfaces, before.surfaces);
    EXPECT_EQ(HardwareDecodeBudget::usage().reservedBytes, before.reservedBytes);
    EXPECT_EQ(HardwareDecodeBudget::usage().pools, before.pools);
}

TEST(MediaSourceTest, SurfacePressureIsBoundedAndResumesAfterClientRelease) {
    renderer::D3D11Context::instance().createDevice();
    if (!renderer::D3D11Context::instance().device()) GTEST_SKIP() << "No D3D11 device";
    auto config = sourceConfig();
    config.hardware = true;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    const auto before = HardwareDecodeBudget::usage();
    std::vector<VideoSample> held;
    int n = 0;
    for (; n < 64; ++n) {
        auto picture = source->videoFrame({n, {1, 24}});
        if (!picture) {
            EXPECT_EQ(picture.reason, Reason::Resource) << picture.error;
            break;
        }
        if (source->info().backend != Backend::D3D11VA) GTEST_SKIP() << source->info().fallback;
        held.push_back(std::move(picture.value));
    }
    ASSERT_GT(n, 0);
    ASSERT_LT(n, 64);
    EXPECT_EQ(source->statistics().fallbacks, 0u);
    EXPECT_LE(HardwareDecodeBudget::usage().surfaces - before.surfaces, 32u);
    held.clear();
    auto retried = source->videoFrame({n, {1, 24}});
    ASSERT_TRUE(retried) << retried.error;
    EXPECT_TRUE(retried.value.covers({n, {1, 24}}));
    EXPECT_EQ(source->info().backend, Backend::D3D11VA);
    source->close();
    retried = {};
    EXPECT_EQ(HardwareDecodeBudget::usage().surfaces, before.surfaces);
    EXPECT_EQ(HardwareDecodeBudget::usage().pools, before.pools);
}

TEST(MediaSourceTest, PrefetchedPacketsDoNotCrossSeekEofOrCancellation) {
    auto config = sourceConfig();
    auto reference = createMediaSource();
    ASSERT_TRUE(reference->open(config));
    auto source = createMediaSource();
    config.prefetch = true;
    ASSERT_TRUE(source->open(config));
    for (int frame : {0, 2, 140, 239, 1, 0, 81}) {
        auto expected = reference->videoFrame({frame, {1, 24}});
        auto actual = source->videoFrame({frame, {1, 24}});
        ASSERT_TRUE(expected);
        ASSERT_TRUE(actual) << actual.error;
        EXPECT_EQ(expected.value.frame->pts(), actual.value.frame->pts());
        EXPECT_EQ(std::memcmp(expected.value.frame->get()->data[0], actual.value.frame->get()->data[0], 160), 0);
        if (frame == 1) {
            std::atomic<int> polls = 0;
            auto cancelled = source->videoFrame({47, {1, 24}}, {1, [&] { return ++polls > 20; }});
            EXPECT_EQ(cancelled.status, Status::Cancelled);
        }
    }
    EXPECT_GT(source->statistics().prefetched, 0u);
}

TEST(MediaSourceTest, ExactReleaseAndStrictExportNeverReuseApproximateScrubPictures) {
    for (auto policy : {CompositionErrorPolicy::Preview, CompositionErrorPolicy::Strict}) {
        CompositionExecutor executor;
        ASSERT_TRUE(executor.openSource(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD, {false, policy}));
        auto first = executor.videoFrame(12, {1, {}, 0.25});
        ASSERT_TRUE(first);
        ASSERT_TRUE(first.value.source);
        const auto decoded = executor.statistics().videoFrames;
        auto scrub = executor.videoFrame(4, {2, {}, 0.25});
        ASSERT_TRUE(scrub);
        ASSERT_TRUE(scrub.value.source);
        if (policy == CompositionErrorPolicy::Preview) {
            EXPECT_TRUE(scrub.value.approximate);
            EXPECT_EQ(scrub.value.source->pts(), 0);
            EXPECT_EQ(executor.statistics().videoFrames, decoded);
            EXPECT_NEAR(scrub.value.maxSourceErrorSeconds, 4.0 / 24, 1e-10);
        } else {
            EXPECT_FALSE(scrub.value.approximate);
            EXPECT_GT(scrub.value.source->pts(), 0);
        }
        auto release = executor.videoFrame(4, {3});
        ASSERT_TRUE(release);
        EXPECT_FALSE(release.value.approximate);
        EXPECT_EQ(av_compare_ts(release.value.source->pts(), release.value.source->get()->time_base,
                                4, {1, 24}), 0);
        EXPECT_EQ(executor.statistics().opens, 1u);
        EXPECT_EQ(executor.statistics().audioFrames, 0u);
    }
}

TEST(MediaSourceTest, InteractiveKeyMustRespectClipInPointAndTolerance) {
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(sourceConfig()));
    for (auto access : {Context{2, {}, 0.1}, Context{3, {}, 0.25, 0.05}}) {
        ASSERT_TRUE(source->videoFrame({12, {1, 24}}, {1, {}, 0.25}));
        auto sample = source->videoFrame({4, {1, 24}}, access);
        ASSERT_TRUE(sample);
        EXPECT_FALSE(sample.value.approximate);
        EXPECT_TRUE(sample.value.covers({4, {1, 24}}));
    }
}

TEST(MediaSourceTest, SkippingPreRollMatchesEveryPlaneAndTheFollowingPicture) {
    auto reference = createMediaSource();
    auto source = createMediaSource();
    auto config = sourceConfig();
    ASSERT_TRUE(reference->open(config));
    config.skipNonReference = true;
    ASSERT_TRUE(source->open(config));
    for (int frame : {93, 94, 31, 32, 190, 191, 192, 193, 45, 46, 4, 5}) {
        auto expected = reference->videoFrame({frame, {1, 24}});
        auto actual = source->videoFrame({frame, {1, 24}});
        ASSERT_TRUE(expected);
        ASSERT_TRUE(actual) << actual.error;
        const auto* a = expected.value.frame->get();
        const auto* b = actual.value.frame->get();
        ASSERT_EQ(a->pts, b->pts);
        ASSERT_EQ(a->format, AV_PIX_FMT_YUV420P);
        ASSERT_EQ(b->format, a->format);
        for (int p = 0; p < 3; ++p)
            for (int y = 0; y < (a->height >> (p ? 1 : 0)); ++y)
                ASSERT_EQ(std::memcmp(a->data[p] + y * a->linesize[p], b->data[p] + y * b->linesize[p],
                                      a->width >> (p ? 1 : 0)), 0);
    }
    EXPECT_GT(source->statistics().skipPackets, 0u);
    EXPECT_LT(source->statistics().videoFrames, reference->statistics().videoFrames);
}

TEST(MediaSourceTest, ReadEpochIsIndependentOfRequestGenerationAndFlushesPendingPackets) {
    const auto before = PacketQueue::totalBytes();
    {
        PacketReader reader;
        ASSERT_GE(reader.input.open(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD), 0);
        SourceInfo info;
        info.videoStream = 0;
        Statistics stats;
        reader.prefetch = true;
        const auto epoch = reader.epoch();
        auto first = reader.next(true, info, {1}, stats);
        ASSERT_EQ(first.status, demuxer::ReadStatus::Packet);
        reader.join();
        if (stats.prefetched) {
            EXPECT_GT(PacketQueue::totalBytes(), before);
            EXPECT_LT(PacketQueue::totalBytes() - before, PacketQueue::maxPacket);
        }
        auto second = reader.next(true, info, {2}, stats);
        ASSERT_EQ(second.status, demuxer::ReadStatus::Packet);
        EXPECT_EQ(second.frame.metadata.generation, 2u);
        EXPECT_EQ(epoch, reader.epoch());
        ASSERT_GE(reader.seek(0, 0), 0);
        EXPECT_GT(reader.epoch(), epoch);
        EXPECT_EQ(PacketQueue::totalBytes(), before);
        auto replay = reader.next(true, info, {3}, stats);
        ASSERT_EQ(replay.status, demuxer::ReadStatus::Packet);
        EXPECT_EQ(first.frame.metadata.pts, replay.frame.metadata.pts);
        EXPECT_NE(second.frame.metadata.pts, replay.frame.metadata.pts);
    }
    EXPECT_EQ(PacketQueue::totalBytes(), before);
}

TEST(MediaSourceTest, PoolNeverEvictsBusySessionsAndVersionsDoNotAlias) {
    static_assert(!std::is_copy_constructible_v<SessionLease>);
    DecoderSessionPool pool;
    pool.capacity = 1;
    auto config = sourceConfig();
    {
        auto active = pool.borrow(config, {});
        ASSERT_TRUE(active);
        auto lease = std::move(active.value);
        EXPECT_FALSE(active.value);
        EXPECT_EQ(pool.borrow(config, {}).reason, Reason::Resource);
        EXPECT_EQ(pool.statistics().opens, 1u);
    }
    ASSERT_TRUE(pool.borrow(config, {17}));
    EXPECT_EQ(pool.statistics().opens, 1u);
    ++config.version;
    ASSERT_TRUE(pool.borrow(config, {18}));
    EXPECT_EQ(pool.statistics().opens, 2u);
}

TEST(MediaSourceTest, AdjacentCutsReuseOneInputAcrossGenerationsAndUndoTheCutExactly) {
    CompositionPlan plan;
    plan.settings = TimelineSettings::fromTimelineSettings(160, 90, 30);
    plan.frameCount = 60;
    CompositionClip left;
    left.id = "left";
    left.mediaRef = "shared";
    left.sourcePath = HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
    left.durationFrames = 30;
    auto right = left;
    right.id = "right";
    right.startFrame = right.trimStartFrame = 30;
    plan.tracks = {{"track", ClipType::Video, false, false, {left, right}}};
    CompositionExecutor executor;
    ASSERT_TRUE(executor.open(plan, {}));
    uint64_t generation = 0;
    for (const int frame : {28, 29, 30, 31, 29, 30}) {
        auto video = executor.videoFrame(frame, {++generation});
        ASSERT_TRUE(video) << video.error;
        ASSERT_EQ(video.value.layers.size(), 1u);
        const auto& layer = video.value.layers.front();
        EXPECT_EQ(layer.clipId, frame < 30 ? "left" : "right");
        EXPECT_EQ(video.value.generation, generation);
        EXPECT_EQ(av_compare_ts(layer.frame->pts(), layer.frame->timeBase().toAVRational(),
                                frame * 24 / 30, {1, 24}), 0);
    }
    EXPECT_EQ(executor.statistics().opens, 1u);
    EXPECT_EQ(executor.statistics().reopens, 0u);
}

TEST(MediaSourceTest, LiveInputCannotUseASeekToRecoverUncachedHistory) {
    const MediaTime cursor{10, {1, 24}};
    EXPECT_EQ(chooseSeek({9, {1, 24}}, cursor, false, MediaTime{}), SeekAction::Unreachable);
    EXPECT_EQ(chooseSeek({10, {1, 24}}, cursor, false, {}), SeekAction::Advance);
    EXPECT_EQ(chooseSeek({900, {1, 24}}, cursor, false, {cursor}), SeekAction::Advance);
}

TEST(MediaSourceTest, PacketAdmissionStopsAtTheLimitAndPreservesDecodeOrder) {
    const auto baseline = PacketQueue::totalBytes();
    PacketQueue queue;
    for (int i = 0; i < 1024; ++i) {
        ASSERT_TRUE(queue.reserveRead());
        auto packet = std::make_shared<Packet>(1);
        packet->pts = i ^ 1;
        packet->sideData.push_back({0, {1, 2, 3}});
        queue.push(false, MediaFrame::packet(packet, 1));
    }
    EXPECT_EQ(queue.bytes(), 4096u);
    EXPECT_EQ(PacketQueue::totalBytes(), baseline + 4096);
    EXPECT_FALSE(queue.reserveRead());
    for (int i = 0; i < 1024; ++i) {
        auto frame = queue.pop(false, 2);
        ASSERT_EQ(frame.metadata.generation, 2u);
        EXPECT_EQ(std::get<PacketPtr>(frame.payload)->pts, i ^ 1);
    }
    ASSERT_TRUE(queue.reserveRead());
    queue.clear();
    EXPECT_EQ(PacketQueue::totalBytes(), baseline);
}

TEST(MediaSourceTest, PublishedSoftwarePixelsCannotOverwriteWorkingPicture) {
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(sourceConfig()));
    auto first = source->videoFrame({0, {1, 24}});
    ASSERT_TRUE(first);
    auto* image = first.value.frame->get();
    const auto pixel = image->data[0][0];
    image->data[0][0] ^= 0xff;
    image->pts = -1;
    auto repeated = source->videoFrame({0, {1, 24}});
    ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated.value.frame->get()->pts, 0);
    EXPECT_EQ(repeated.value.frame->get()->data[0][0], pixel);
    EXPECT_EQ(source->statistics().videoHits, 1u);
}

TEST(MediaSourceTest, FailedOpensAreBoundToSourceVersionAndCancellationIsNotCached) {
    DecoderSessionPool pool;
    auto config = sourceConfig();
    config.path += ".missing";
    EXPECT_EQ(pool.borrow(config, {1, [] { return true; }}).status, Status::Cancelled);
    for (int i = 0; i < 8; ++i)
        EXPECT_EQ(pool.borrow(config, {}).reason, Reason::Open);
    EXPECT_EQ(pool.statistics().opens, 1u);
    ++config.version;
    EXPECT_EQ(pool.borrow(config, {}).reason, Reason::Open);
    EXPECT_EQ(pool.statistics().opens, 2u);
}

TEST(MediaSourceTest, IndexCandidatesAreOrderedAndValueOwned) {
    PacketReader reader;
    ASSERT_GE(reader.input.open(sourceConfig().path), 0);
    const auto& video = reader.input.streams().front();
    const auto ticks = av_rescale_q(5, {1, 1}, video.codec.timeBase.toAVRational());
    auto window = reader.input.keyframes(video.index, ticks);
    ASSERT_TRUE(window.covered && window.before && window.earlier && window.next);
    reader.input.close();
    EXPECT_LT(*window.earlier, *window.before);
    EXPECT_LE(*window.before, ticks);
    EXPECT_GT(*window.next, ticks);
}

TEST(MediaSourceTest, HistoryLookupDoesNotMoveDecoderOrExposeCachedPixels) {
    auto config = sourceConfig();
    config.historyFrames = 2;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    auto original = source->videoFrame({});
    ASSERT_TRUE(original);
    auto pixel = original.value.frame->get()->data[0][0];
    ASSERT_TRUE(source->videoFrame({1, {1, 24}}));
    auto replay = source->videoFrame({});
    ASSERT_TRUE(replay);
    replay.value.frame->get()->data[0][0] ^= 255;
    auto check = source->videoFrame({});
    ASSERT_TRUE(check);
    EXPECT_EQ(check.value.frame->get()->data[0][0], pixel);
    ASSERT_TRUE(source->videoFrame({2, {1, 24}}));
    EXPECT_TRUE(source->covers({}));
    EXPECT_FALSE(source->covers({1, {1, 24}}));
    EXPECT_EQ(source->statistics().seeks, 0u);
    EXPECT_EQ(source->statistics().videoFrames, 4u);
}

TEST(MediaSourceTest, OneSlotAndParallelBatchesPreserveLayerOrderAndShareIdenticalPictures) {
    CompositionPlan plan;
    plan.frameCount = 12;
    for (int i = 0; i < 3; ++i) {
        CompositionClip clip;
        clip.id = "clip" + std::to_string(i);
        clip.sourcePath = HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
        clip.durationFrames = 12;
        clip.trimStartFrame = i == 1 ? 120 : 0;
        plan.tracks.push_back({"track" + std::to_string(i), ClipType::Video, false, false, {clip}});
    }
    for (size_t capacity : {1, 2}) {
        CompositionExecutor executor;
        CompositionExecutor::Options options;
        options.sessionLimit = capacity;
        options.parallel = true;
        ASSERT_TRUE(executor.open(plan, options));
        auto result = executor.videoFrame(0);
        ASSERT_TRUE(result) << result.error;
        const auto& layers = result.value.layers;
        ASSERT_EQ(layers.size(), 3u);
        EXPECT_EQ(layers[0].frame, layers[2].frame);
        EXPECT_LT(layers[0].frame->pts(), layers[1].frame->pts());
        EXPECT_EQ(layers[2].trackId, "track2");
        EXPECT_EQ(executor.statistics().opens, capacity);
    }
}

TEST(MediaSourceTest, VersionedPlanResolvesAudioAndRoutesIndependentChannelsAcrossReopens) {
    Timeline timeline;
    timeline.fps = 30;
    timeline.id = "test";
    Track track;
    track.id = "track";
    Clip clip;
    clip.mediaRef = "media";
    clip.id = "cut";
    clip.durationFrames = 60;
    clip.audioSelection = {AudioSelection::Mode::All, {}, {{0, 0, 1.0f}, {1, 1, 0.5f}}};
    track.clips.push_back(clip);
    timeline.tracks.push_back(track);
    MediaManifest manifest;
    MediaManifestEntry entry;
    entry.id = clip.mediaRef;
    entry.source.path = HEISENBERG_TEST_MULTIAUDIO;
    entry.duration = 2.0;
    ASSERT_TRUE(manifest.add(entry));
    CompositionPlan plan;
    std::string error;
    ASSERT_TRUE(CompositionBuilder::build(timeline, manifest, {}, plan, &error)) << error;
    auto& resolved = plan.tracks.front().clips.front();
    ASSERT_TRUE(resolved.resolvedAudio);
    ASSERT_EQ(resolved.resolvedAudio->size(), 2u);
    EXPECT_EQ(resolved.resolvedAudio->at(0).rate, 48000);
    EXPECT_EQ(resolved.resolvedAudio->at(1).rate, 44100);
    EXPECT_TRUE(resolved.resolvedAudio->at(1).preferred);
    CompositionExecutor executor;
    ASSERT_TRUE(executor.open(plan, {}));
    ASSERT_TRUE(executor.videoFrame(0));
    auto pcm = executor.audioSamples(0, 9600);
    ASSERT_TRUE(pcm) << pcm.error;
    auto source = createMediaSource();
    auto config = sourceConfig();
    config.path = entry.source.path;
    config.audioSelection = clip.audioSelection;
    ASSERT_TRUE(source->open(config));
    auto actual = source->audioSamples(0, 9600);
    ASSERT_TRUE(actual);
    for (int n = 0; n < 9600; ++n) {
        ASSERT_FLOAT_EQ(pcm.value->sampleRo(0, n), actual.value[0].pcm->sampleRo(0, n));
        ASSERT_FLOAT_EQ(pcm.value->sampleRo(1, n), actual.value[1].pcm->sampleRo(0, n) * 0.5f);
    }
    const auto opened = executor.statistics().opens;
    resolved.id = "recut";
    ASSERT_TRUE(executor.open(plan, {}));
    ASSERT_TRUE(executor.videoFrame(0));
    ASSERT_TRUE(executor.audioSamples(0, 3072));
    EXPECT_EQ(executor.statistics().opens, opened);
    ++resolved.sourceVersion;
    ASSERT_TRUE(executor.open(plan, {}));
    ASSERT_TRUE(executor.videoFrame(0));
    EXPECT_GT(executor.statistics().opens, opened);
    config.resolvedAudio = resolved.resolvedAudio;
    config.resolvedAudio->front().rate = 1;
    EXPECT_EQ(source->open(config).reason, Reason::MissingStream);
}

TEST(MediaSourceTest, DeviceGenerationChangeRestoresExactFrameWithoutRewindingAudio) {
    auto& device = renderer::D3D11Context::instance();
    device.createDevice();
    auto id = device.identity();
    if (!id.valid) GTEST_SKIP() << "No D3D11 device";
    for (bool fallback : {true, false}) {
        auto state = id;
        DecoderSession session([&] { return state; });
        auto config = sourceConfig();
        config.hardware = true;
        config.allowFallback = fallback;
        ASSERT_TRUE(session.open(config, {}));
        auto first = session.videoFrame({23, {1, 24}}, {});
        ASSERT_TRUE(first) << first.error;
        ASSERT_EQ(session.info().backend, Backend::D3D11VA);
        ASSERT_TRUE(session.audioSamples(0, 8192, {}));
        const auto audio = session.statistics().audioFrames;
        ++state.generation;
        EXPECT_EQ(session.videoFrame({24, {1, 24}}, {2, [] { return true; }}).status, Status::Cancelled);
        auto recovered = session.videoFrame({24, {1, 24}}, {3});
        if (fallback) {
            ASSERT_TRUE(recovered) << recovered.error;
            EXPECT_TRUE(recovered.value.covers({24, {1, 24}}));
            EXPECT_EQ(session.info().backend, Backend::Software);
            auto following = session.videoFrame({25, {1, 24}}, {4});
            ASSERT_TRUE(following);
            EXPECT_TRUE(following.value.covers({25, {1, 24}}));
        } else EXPECT_EQ(recovered.reason, Reason::Backend);
        EXPECT_EQ(session.statistics().fallbacks, fallback ? 1u : 0u);
        ASSERT_TRUE(session.audioSamples(0, 8192, {}));
        EXPECT_EQ(session.statistics().audioFrames, audio);
    }
}

TEST(MediaSourceTest, ProcessBudgetsSurvivePressureAndReleaseOnClose) {
    using Sessions = Reservation<Resource::Sessions>;
    using Inputs = Reservation<Resource::Inputs>;
    using Video = Reservation<Resource::VideoBytes>;
    using Audio = Reservation<Resource::AudioBytes>;
    const auto sessions = Sessions::used(), inputs = Inputs::used(), video = Video::used(), audio = Audio::used();
    auto config = sourceConfig();
    config.historyFrames = 2;
    auto source = createMediaSource();
    {
        Sessions reserve;
        ASSERT_TRUE(reserve.grow(Sessions::limit - sessions));
        EXPECT_EQ(source->open(config).reason, Reason::Resource);
    }
    ASSERT_TRUE(source->open(config));
    ASSERT_TRUE(source->videoFrame({}));
    ASSERT_TRUE(source->audioSamples(0, 4096));
    EXPECT_EQ(Inputs::used(), inputs + 2);
    EXPECT_GT(Video::used(), video);
    EXPECT_GT(Audio::used(), audio);
    source->close();
    EXPECT_EQ(Sessions::used(), sessions);
    EXPECT_EQ(Inputs::used(), inputs);
    EXPECT_EQ(Video::used(), video);
    EXPECT_EQ(Audio::used(), audio);
}

TEST(MediaSourceTest, GlobalPressureEvictsOnlyIdleSeekableSessionsBeforeRetry) {
    using Sessions = Reservation<Resource::Sessions>;
    Sessions reserve;
    ASSERT_TRUE(reserve.grow(Sessions::limit - Sessions::used() - 1));
    DecoderSessionPool pool;
    auto config = sourceConfig();
    auto active = pool.borrow(config, {});
    ASSERT_TRUE(active);
    ++config.version;
    EXPECT_EQ(pool.borrow(config, {}).reason, Reason::Resource);
    active.value = {};
    auto replacement = pool.borrow(config, {});
    ASSERT_TRUE(replacement);
    EXPECT_TRUE(replacement.value->videoFrame({}));
    EXPECT_EQ(pool.statistics().opens, 2u);
}

TEST(MediaSourceTest, SharedQueueHighWaterDrainsTheOtherLaneWithoutDroppingPicturesOrPcm) {
    for (bool videoFirst : {false, true}) {
        auto config = sourceConfig();
        auto reference = createMediaSource();
        ASSERT_TRUE(reference->open(config));
        config.sharedInput = true;
        config.maxQueuedPackets = 4;
        auto shared = createMediaSource();
        ASSERT_TRUE(shared->open(config));
        auto video = [&] {
            for (int n : {0, 1, 8, 15, 18}) {
                auto expected = reference->videoFrame({n, {1, 24}});
                auto actual = shared->videoFrame({n, {1, 24}});
                ASSERT_TRUE(expected);
                ASSERT_TRUE(actual) << actual.error;
                EXPECT_EQ(actual.value.frame->pts(), expected.value.frame->pts());
                EXPECT_EQ(std::memcmp(actual.value.frame->get()->data[0], expected.value.frame->get()->data[0], 160), 0);
            }
        };
        auto audio = [&] {
            auto expected = reference->audioSamples(0, 38000);
            auto actual = shared->audioSamples(0, 38000);
            ASSERT_TRUE(expected);
            ASSERT_TRUE(actual) << actual.error;
            ASSERT_EQ(actual.value.front().valid, expected.value.front().valid);
            auto a = actual.value.front().pcm;
            auto b = expected.value.front().pcm;
            ASSERT_TRUE(a && b);
            ASSERT_EQ(a->bytes(), b->bytes());
            EXPECT_EQ(std::memcmp(a->dataRo(), b->dataRo(), a->bytes()), 0);
        };
        if (videoFirst) { video(); audio(); } else { audio(); video(); }
        EXPECT_GT(shared->statistics().pressureRelief, 0u);
        EXPECT_GT(shared->statistics().packetStalls, 0u);
        EXPECT_EQ(shared->statistics().opens, 1u);
    }
}

TEST(MediaSourceTest, TemporalRequestsAreExactDeduplicatedAndClippedAtCuts) {
    CompositionPlan plan;
    plan.frameCount = 12;
    plan.settings = TimelineSettings::fromTimelineSettings(160, 90, 24);
    CompositionClip clip;
    clip.id = "temporal";
    clip.sourcePath = HEISENBERG_TEST_EXECUTOR_LOOKAHEAD;
    clip.trimStartFrame = 48;
    clip.durationFrames = 12;
    clip.temporalInputs = {{-1, 1, 2}, {0, 2, 0}};
    plan.tracks = {{"track", ClipType::Video, false, false, {clip}}};
    CompositionExecutor executor;
    CompositionExecutor::Options options;
    options.errorPolicy = CompositionErrorPolicy::Preview;
    options.skipNonReference = true;
    options.sessionLimit = 1;
    ASSERT_TRUE(executor.open(plan, options));
    for (int n : {6, 0, 11}) {
        auto result = executor.videoFrame(n, {10, {}, 0.25});
        ASSERT_TRUE(result) << result.error;
        ASSERT_FALSE(result.value.approximate || result.value.degraded);
        ASSERT_EQ(result.value.layers.size(), 1u);
        const auto& layer = result.value.layers[0];
        int zero = 0;
        for (const auto& dependency : layer.temporal) {
            ASSERT_TRUE(dependency.frame);
            if (!dependency.offset) {
                ++zero;
                EXPECT_EQ(dependency.frame, layer.frame);
            }
            EXPECT_EQ(dependency.warmup, dependency.offset < -1);
            EXPECT_GE(n + dependency.offset, 0);
            EXPECT_LT(n + dependency.offset, 12);
            EXPECT_EQ(av_compare_ts(dependency.frame->pts(), dependency.frame->timeBase().toAVRational(),
                                    48 + n + dependency.offset, {1, 24}), 0);
        }
        EXPECT_EQ(zero, 2);
        EXPECT_EQ(layer.temporal.size(), n == 6 ? 8u : 5u);
    }
    EXPECT_EQ(executor.statistics().skipPackets, 0u);
    EXPECT_EQ(executor.statistics().opens, 1u);
}

TEST(MediaSourceTest, SeekCostAccountsForDecoderPipelineAndBackwardHistory) {
    MediaTime target{125, {1, 24}}, key{120, {1, 24}};
    auto jump = planSeek(target, MediaTime{90, {1, 24}}, true, key, {24, 1}, 8);
    EXPECT_EQ(jump.reason, SeekReason::IndexedJump);
    EXPECT_NEAR(jump.jumpSeconds, 13.0 / 24, 0.00001);
    auto step = planSeek(target, MediaTime{115, {1, 24}}, true, key, {24, 1}, 8);
    EXPECT_EQ(step.action, SeekAction::Advance);
    EXPECT_FALSE(step.allowSkip);
    auto back = planSeek(target, MediaTime{130, {1, 24}}, true, key, {24, 1}, 8);
    EXPECT_EQ(back.reason, SeekReason::PastCursor);
}

TEST(MediaSourceTest, ForwardOnlyDequeuesHistoryAndRejectsCloningOrUnsafeRewind) {
    auto config = sourceConfig();
    config.forwardOnly = true;
    config.historyFrames = 2;
    config.maxQueuedPackets = 4;
    DecoderSessionPool pool;
    auto leased = pool.borrow(config, {});
    ASSERT_TRUE(leased);
    auto& source = leased.value;
    EXPECT_FALSE(source->info().seekable);
    EXPECT_EQ(pool.borrow(config, {}).reason, Reason::Resource);
    for (int n : {0, 4, 9}) ASSERT_TRUE(source->videoFrame({n, {1, 24}}));
    auto state = source->state();
    ASSERT_TRUE(state.frontier && state.delivered);
    ASSERT_TRUE(source->videoFrame({4, {1, 24}}));
    auto replay = source->state();
    ASSERT_TRUE(replay.frontier && replay.delivered);
    EXPECT_EQ(replay.frontier->ticks, state.frontier->ticks);
    EXPECT_LT(*replay.delivered, *state.delivered);
    EXPECT_EQ(source->videoFrame({0, {1, 24}}).reason, Reason::Unreachable);
    ASSERT_TRUE(source->videoFrame({10, {1, 24}}));
    ASSERT_TRUE(source->audioSamples(0, 4800));
    EXPECT_EQ(source->statistics().opens, 1u);
    EXPECT_EQ(source->statistics().seeks, 0u);
}

TEST(MediaSourceTest, RetryableReadAndBlockedPrefetchCancelWithoutStrandingReservation) {
    using namespace std::chrono_literals;
    using Result = demuxer::DemuxContext::ReadResult;
    using ReadStatus = demuxer::ReadStatus;
    const auto initial = PacketQueue::totalBytes();
    std::promise<void> started;
    auto entered = started.get_future();
    std::atomic<int> calls{0};
    PacketReader reader([&](uint64_t generation, const std::atomic_bool& stopping) -> Result {
        switch (++calls) {
        case 1: return {ReadStatus::Again, {}, AVERROR(EAGAIN)};
        case 2: {
            auto packet = std::make_shared<Packet>(4);
            packet->streamIndex = 0;
            auto frame = MediaFrame::packet(packet, generation);
            frame.metadata.streamIndex = 0;
            return {ReadStatus::Packet, std::move(frame)};
        }
        default:
            started.set_value();
            while (!stopping.load()) std::this_thread::sleep_for(1ms);
            return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
        }
    });
    Statistics stats;
    SourceInfo info;
    info.videoStream = 0;
    reader.prefetch = true;
    ASSERT_EQ(reader.next(true, info, {}, stats).status, ReadStatus::Packet);
    ASSERT_EQ(entered.wait_for(2s), std::future_status::ready);
    auto start = std::chrono::steady_clock::now();
    reader.stop();
    reader.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    EXPECT_EQ(calls.load(), 3);
    EXPECT_EQ(reader.next(true, info, {}, stats).status, ReadStatus::Cancelled);
    EXPECT_EQ(PacketQueue::totalBytes(), initial);
}

TEST(MediaSourceTest, NormalizingStreamTimestampsNeverWrapsOrProducesMissingTime) {
    EXPECT_TRUE(Stream::canNormalize(-1, 120));
    EXPECT_TRUE(Stream::canNormalize(INT64_MAX - 3, -3));
    EXPECT_FALSE(Stream::canNormalize(INT64_MAX, -1));
    EXPECT_FALSE(Stream::canNormalize(INT64_MIN + 3, 3));
    EXPECT_FALSE(Stream::canNormalize(INT64_MIN, 0));
    EXPECT_FALSE(Stream::canNormalize(0, INT64_MIN));
}

TEST(MediaSourceTest, ChangingEightChannelLayoutRebuildsTheSpeakerMatrix) {
    AudioResampler shared;
    std::shared_ptr<AudioFrame> previous;
    for (auto layout : {ChannelLayout::_7_1, ChannelLayout::_7_1_Wide, ChannelLayout::_7_1}) {
        AudioFrame input;
        input.setSpec({48000, 8, layout});
        input.setSamples(16, true);
        for (int c = 0; c < 8; ++c) input.sampleRw(c, c) = 1;
        const AudioSpec stereo{48000, 2, ChannelLayout::Stereo};
        auto actual = shared.convert(input, stereo);
        AudioResampler isolated;
        auto expected = isolated.convert(input, stereo);
        ASSERT_TRUE(actual && expected);
        ASSERT_EQ(actual->samples(), 16);
        ASSERT_EQ(std::memcmp(actual->dataRo(), expected->dataRo(), expected->bytes()), 0);
        if (previous) EXPECT_NE(std::memcmp(previous->dataRo(), actual->dataRo(), actual->bytes()), 0);
        previous = actual;
    }
}

TEST(MediaSourceTest, AudioCacheChargesBackingCapacityAndReleasesOnEviction) {
    using Budget = Reservation<Resource::AudioBytes>;
    const auto before = Budget::used();
    {
        AudioSampleCache cache;
        auto frame = std::make_shared<AudioFrame>();
        frame->setSpec({48000, 2, ChannelLayout::Stereo});
        frame->setPosition(0);
        frame->setSamples(4096, true);
        frame->setSamples(64, true);
        ASSERT_TRUE(cache.append(frame, 0));
        EXPECT_EQ(Budget::used() - before, frame->capacityBytes());
    }
    EXPECT_EQ(Budget::used(), before);
}

TEST(MediaSourceTest, HardwareInstanceCapHonoursFallbackPolicyAndLeavesAudioUsable) {
    using Budget = Reservation<Resource::HardwareSessions>;
    renderer::D3D11Context::instance().createDevice();
    if (!renderer::D3D11Context::instance().identity().valid) GTEST_SKIP();
    Budget full;
    ASSERT_TRUE(full.grow(Budget::limit - Budget::used()));
    auto source = createMediaSource();
    auto config = sourceConfig();
    config.hardware = true;
    config.allowFallback = false;
    ASSERT_TRUE(source->open(config));
    EXPECT_EQ(source->videoFrame({}).reason, Reason::Resource);
    ASSERT_TRUE(source->audioSamples(0, 512));
    config.allowFallback = true;
    ASSERT_TRUE(source->open(config));
    ASSERT_TRUE(source->videoFrame({}));
    EXPECT_EQ(source->info().backend, Backend::Software);
    EXPECT_EQ(source->statistics().fallbacks, 1u);
}

TEST(MediaSourceTest, RewindAcrossCachedSuffixPinsAllPreviouslyDecodedSamples) {
    auto config = sourceConfig();
    config.path = HEISENBERG_TEST_LONG_AUDIO;
    auto baseline = createMediaSource();
    auto source = createMediaSource();
    ASSERT_TRUE(baseline->open(config));
    ASSERT_TRUE(source->open(config));
    auto sequential = baseline->audioSamples(0, 103000);
    ASSERT_TRUE(sequential);
    ASSERT_TRUE(source->audioSamples(96000, 103000));
    const auto split = source->state().audio.front().discardedBefore;
    ASSERT_GT(split, 2000);
    ASSERT_LT(split, 96000);
    const auto reused = source->statistics().audioReusedSamples;
    const auto begin = split - 1024;
    auto overlap = source->audioSamples(begin, split + 2048);
    ASSERT_TRUE(overlap) << overlap.error;
    ASSERT_EQ(overlap.value[0].pcm->samples(), 3072);
    EXPECT_EQ(source->statistics().audioReusedSamples - reused, 2048u);
    EXPECT_EQ(source->state().audio.front().delivered, split + 2048);
    for (int c = 0; c < 2; ++c)
        EXPECT_EQ(std::memcmp(overlap.value[0].pcm->channelRo(c),
            sequential.value[0].pcm->channelRo(c) + begin, 3072 * sizeof(float)), 0);
}

TEST(MediaSourceTest, StaleFileSnapshotFailsEvenBeforeFirstLazyOpen) {
    auto config = sourceConfig();
    config.fileVersion = 1;
    auto source = createMediaSource();
    auto result = source->open(config);
    EXPECT_EQ(result.status, Status::Failure);
    EXPECT_EQ(result.reason, Reason::Open);
    EXPECT_EQ(source->statistics().opens, 0);
}

TEST(MediaSourceTest, SeekInterruptsBlockedPrefetchAndResumesInNewEpoch) {
    using namespace std::chrono_literals;
    using Result = demuxer::DemuxContext::ReadResult;
    using demuxer::ReadStatus;
    std::promise<void> started;
    auto entered = started.get_future();
    int calls = 0;
    Statistics stats;
    PacketReader reader([&](uint64_t generation, const std::atomic_bool& stop) -> Result {
        if (++calls == 2) {
            started.set_value();
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (!stop && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
            return {ReadStatus::Cancelled, {}, AVERROR_EXIT};
        }
        auto packet = std::make_shared<Packet>(4);
        auto frame = MediaFrame::packet(packet, generation);
        frame.metadata.streamIndex = 0;
        return {ReadStatus::Packet, std::move(frame)};
    });
    ASSERT_GE(reader.input.open(sourceConfig().path), 0);
    SourceInfo info;
    info.videoStream = 0;
    reader.prefetch = true;
    const auto epoch = reader.epoch();
    ASSERT_EQ(reader.next(true, info, {}, stats).status, ReadStatus::Packet);
    ASSERT_EQ(entered.wait_for(2s), std::future_status::ready);
    auto start = std::chrono::steady_clock::now();
    ASSERT_GE(reader.seek(0, 0), 0);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    EXPECT_GT(reader.epoch(), epoch);
    EXPECT_FALSE(reader.interrupted());
    auto result = reader.next(true, info, {42}, stats);
    ASSERT_EQ(result.status, ReadStatus::Packet);
    EXPECT_EQ(result.frame.metadata.generation, 42);
    reader.join();
}

TEST(MediaSourceTest, OpenGopWithReferenceBFramesAndInterruptedSeekMatchesSequentialDecode) {
    auto config = sourceConfig();
    config.path = HEISENBERG_TEST_OPEN_GOP;
    auto reference = createMediaSource();
    ASSERT_TRUE(reference->open(config));
    std::vector<std::shared_ptr<VideoFrame>> pictures;
    for (int n = 0; n < 240; ++n) {
        auto picture = reference->videoFrame({n, {1, 24}});
        ASSERT_TRUE(picture) << picture.error;
        pictures.push_back(picture.value.frame);
    }
    config.skipNonReference = true;
    auto source = createMediaSource();
    ASSERT_TRUE(source->open(config));
    int polls = 0;
    EXPECT_EQ(source->videoFrame({191, {1, 24}}, {1, [&] { return ++polls > 25; }}).status, Status::Cancelled);
    for (int n : {93, 94, 143, 144, 145, 47, 48, 49, 190, 191, 192, 193, 238, 239, 0}) {
        auto decoded = source->videoFrame({n, {1, 24}});
        ASSERT_TRUE(decoded) << n << " " << decoded.error;
        auto* actual = decoded.value.frame->get();
        auto* expected = pictures[n]->get();
        ASSERT_EQ(actual->pts, expected->pts);
        for (int plane = 0; plane < 3; ++plane) {
            int rows = plane ? 45 : 90, width = plane ? 80 : 160;
            for (int y = 0; y < rows; ++y)
                ASSERT_EQ(std::memcmp(expected->data[plane] + y * expected->linesize[plane],
                                      actual->data[plane] + y * actual->linesize[plane], width), 0) << n;
        }
    }
    EXPECT_GT(source->statistics().retries, 0u);
}
}
