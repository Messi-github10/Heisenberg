#include <Preview/VideoEngine.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <Models/Timeline.hpp>
#include <Models/MediaManifest.hpp>
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <mutex>
#include <vector>

using namespace heisenberg;
namespace {
Timeline offlineTimeline(int frames = 9) {
    Timeline value;
    value.id = "offline-timeline"; value.fps = 30;
    Track track; track.id = "video";
    Clip clip; clip.id = "offline"; clip.mediaRef = "missing";
    clip.startFrame = 2; clip.durationFrames = frames - 2;
    track.clips.push_back(clip); value.tracks.push_back(track); return value;
}
template<class Predicate> bool pumpUntil(VideoEngine& engine, Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        int wait = 0; engine.pumpFrame(wait);
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
}

TEST(VideoEngineTransportTest, ReopeningAtPlayheadDecodesBothLayersFromTheFirstPacket) {
    MediaManifest manifest;
    MediaManifestEntry media;
    media.id = "video";
    media.source.path = HEISENBERG_TEST_MEDIA;
    media.duration = 1.0;
    ASSERT_TRUE(manifest.add(media));
    Timeline timeline;
    timeline.id = "grade-preview";
    timeline.fps = 30;
    for (const auto start : {10, 0}) {
        Track track;
        track.id = start ? "top" : "bottom";
        Clip clip;
        clip.id = track.id + "-clip";
        clip.mediaRef = media.id;
        clip.startFrame = start;
        clip.durationFrames = 30 - start;
        track.clips.push_back(clip);
        timeline.tracks.push_back(track);
    }
    CompositionPlan plan;
    std::string error;
    ASSERT_TRUE(CompositionBuilder::build(timeline, manifest, {}, plan, &error)) << error;
    VideoEngine engine;
    engine.setHardwareDecode(false);
    std::vector<DecodedFrame> frames;
    engine.onFrameDecoded = [&](DecodedFrame frame) { frames.push_back(std::move(frame)); };
    DecodedFrame previous;
    for (const int target : {18, 18, 100}) {
        frames.clear();
        ASSERT_TRUE(engine.openComposition(plan, target));
        ASSERT_TRUE(pumpUntil(engine, [&] { return !frames.empty(); }));
        const auto& first = frames.front();
        EXPECT_TRUE(engine.isCurrentFrame(first));
        if (previous.plan) {
            previous.generation = first.generation;
            EXPECT_FALSE(engine.isCurrentFrame(previous));
        }
        previous = first;
        EXPECT_EQ(first.targetPosition, std::min(target, 29));
        ASSERT_EQ(first.layers.size(), 2u);
        EXPECT_EQ(first.layers.front().clipId, "top-clip");
        EXPECT_EQ(first.layers.front().clipLocalFrame, first.targetPosition - 10);
        EXPECT_EQ(first.layers.back().clipId, "bottom-clip");
    }
    engine.shutdown();
}

TEST(VideoEngineTransportTest, OfflineFirstSeekScrubAndEndUseRenderConsumer) {
    VideoEngine engine;
    engine.setHardwareDecode(false);
    const auto renderThread = std::this_thread::get_id();
    std::vector<DecodedFrame> packets;
    engine.onFrameDecoded = [&](DecodedFrame frame) {
        EXPECT_EQ(std::this_thread::get_id(), renderThread);
        packets.push_back(std::move(frame));
    };
    ASSERT_TRUE(engine.openTimeline(offlineTimeline(), MediaManifest{}, ""));
    ASSERT_TRUE(pumpUntil(engine, [&] { return !packets.empty() && engine.snapshot().state == VideoEngine::State::Paused; }));
    EXPECT_TRUE(packets.back().blank);
    EXPECT_FALSE(packets.back().source);
    EXPECT_EQ(packets.back().targetPosition, 0);
    const auto openGeneration = packets.back().generation;
    packets.clear(); engine.seek(4.0 / 30.0);
    ASSERT_TRUE(pumpUntil(engine, [&] { return !packets.empty() && packets.back().targetPosition == 4; }));
    EXPECT_GT(packets.back().generation, openGeneration);
    engine.beginScrub(); engine.scrubToFrame(2); engine.scrubToFrame(7); engine.endScrub(6);
    packets.clear();
    ASSERT_TRUE(pumpUntil(engine, [&] { return !packets.empty() && packets.back().targetPosition == 6
        && engine.snapshot().state == VideoEngine::State::Paused; }));
    engine.play();
    ASSERT_TRUE(pumpUntil(engine, [&] { return engine.snapshot().state == VideoEngine::State::Ended; }));
    EXPECT_NEAR(engine.snapshot().currentTime, 9.0 / 30.0, 1e-6);
    engine.play();
    ASSERT_TRUE(pumpUntil(engine, [&] { return engine.snapshot().state == VideoEngine::State::Playing
        && !packets.empty() && packets.back().targetPosition == 0; }));
    engine.close();
    const auto closed = engine.snapshot().generation;
    packets.clear();
    int wait = 0; engine.pumpFrame(wait);
    EXPECT_TRUE(packets.empty());
    EXPECT_EQ(engine.snapshot().state, VideoEngine::State::Idle);
    EXPECT_EQ(engine.snapshot().generation, closed);
}

TEST(VideoEngineTransportTest, ReopenCancelsQueuedNotificationsAndFrames) {
    VideoEngine engine;
    std::vector<VideoEngine::Task> notifications;
    std::mutex mutex;
    engine.setTaskDispatcher([&](VideoEngine::Task task) { std::lock_guard lock(mutex); notifications.push_back(std::move(task)); });
    int ended = 0;
    engine.onEndOfStream = [&] { ++ended; };
    ASSERT_TRUE(engine.openTimeline(offlineTimeline(4), MediaManifest{}, ""));
    ASSERT_TRUE(pumpUntil(engine, [&] { return engine.snapshot().state == VideoEngine::State::Paused; }));
    engine.close();
    std::vector<VideoEngine::Task> pending;
    { std::lock_guard lock(mutex); pending.swap(notifications); }
    for (auto& task : pending) task();
    EXPECT_EQ(ended, 0);
    EXPECT_EQ(engine.snapshot().state, VideoEngine::State::Idle);
}

TEST(VideoEngineTransportTest, ScrubIsVideoOnlyAndPauseCancelsReleaseResume) {
    std::atomic<uint64_t> lastAudio{0};
    std::vector<DecodedFrame> frames;
    VideoEngine engine;
    engine.setHardwareDecode(false);
    engine.onAudioPrepared = [&](auto, uint64_t generation) { lastAudio.store(generation); };
    engine.onFrameDecoded = [&](DecodedFrame frame) { frames.push_back(std::move(frame)); };
    ASSERT_TRUE(engine.open(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD));
    ASSERT_TRUE(pumpUntil(engine, [&] {
        return !frames.empty() && engine.snapshot().state == VideoEngine::State::Paused;
    }));
    engine.play();
    engine.beginScrub();
    engine.scrubToFrame(120);
    const auto scrub = engine.snapshot().generation;
    ASSERT_TRUE(pumpUntil(engine, [&] { return frames.back().generation == scrub; }));
    EXPECT_EQ(frames.back().targetPosition, 120);
    EXPECT_LT(lastAudio.load(), scrub);
    engine.pause();
    frames.clear();
    engine.scrubToFrame(12);
    engine.scrubToFrame(200);
    engine.endScrub(13);
    const auto released = engine.snapshot().generation;
    ASSERT_TRUE(pumpUntil(engine, [&] {
        return !frames.empty() && engine.snapshot().state == VideoEngine::State::Paused;
    }));
    EXPECT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames.back().generation, released);
    EXPECT_EQ(frames.back().targetPosition, 13);
    EXPECT_FALSE(frames.back().approximate);
    ASSERT_TRUE(frames.back().source);
    const auto& frame = frames.back().source;
    EXPECT_EQ(av_compare_ts(frame->pts(), frame->timeBase().toAVRational(), 13, {1, 24}), 0);
    EXPECT_EQ(lastAudio.load(), released);
    engine.shutdown();
}

TEST(VideoEngineTransportTest, SameTargetReleaseThenImmediatePauseRejectsOldScrubGenerations) {
    VideoEngine engine;
    engine.setHardwareDecode(false);
    engine.setAudioOutputEnabled(false);
    std::vector<DecodedFrame> frames;
    engine.onFrameDecoded = [&](DecodedFrame frame) { frames.push_back(std::move(frame)); };
    ASSERT_TRUE(engine.open(HEISENBERG_TEST_EXECUTOR_LOOKAHEAD));
    ASSERT_TRUE(pumpUntil(engine, [&] { return !frames.empty() && engine.snapshot().state == VideoEngine::State::Paused; }));
    engine.play();
    frames.clear();
    engine.beginScrub();
    engine.scrubToFrame(42);
    auto first = engine.snapshot();
    EXPECT_DOUBLE_EQ(first.currentTime, 42.0 / first.fps);
    engine.scrubToFrame(190);
    engine.scrubToFrame(42);
    const auto latest = engine.snapshot().generation;
    EXPECT_GT(latest, first.generation);
    engine.endScrub(42);
    engine.pause();
    const auto final = engine.snapshot().generation;
    EXPECT_GT(final, latest);
    ASSERT_TRUE(pumpUntil(engine, [&] { return !frames.empty() && engine.snapshot().state == VideoEngine::State::Paused; }));
    EXPECT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames.front().generation, final);
    EXPECT_EQ(frames.front().targetPosition, 42);
    EXPECT_FALSE(frames.front().approximate || frames.front().degraded);
    engine.shutdown();
}
