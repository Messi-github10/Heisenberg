#include <RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp>
#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshotBuilder.hpp>
#include <gtest/gtest.h>

#ifdef VK_VERSION_1_0
#error Native GPU headers leaked into the frame pipeline
#endif

#include <chrono>
#include <future>
#include <cstdlib>
#include <limits>

namespace heisenberg::MultithreadedRendering {
namespace {
using namespace std::chrono_literals;

Snapshot snapshot(uint64_t id, uint64_t generation = 1) {
    renderer::RenderRequest request;
    request.blank = true;
    request.targetFrame = 7;
    return RenderSnapshotBuilder::build(request, id, generation).snapshot;
}

FrameRequest request(uint64_t id, FrameSource source = FrameSource::Refresh) {
    return {snapshot(id), [](FrameCompletion) {}, source};
}

TEST(MultithreadedRendering, SnapshotOwnsRawPlanAndLayersAndRetainsFrames) {
    renderer::RenderRequest r;
    CompositionPlan plan;
    plan.frameCount = 14;
    r.plan = &plan;
    auto native = std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    r.source = VideoFrame::wrap(native, 8);
    r.layers.push_back({r.source, "track", "clip", 6, 0.6});
    std::weak_ptr<VideoFrame> held = r.source;
    auto result = RenderSnapshotBuilder::build(r, 42, 5);
    ASSERT_TRUE(result);
    plan.frameCount = 0;
    r.layers.clear();
    r.source.reset();
    EXPECT_FALSE(held.expired());
    EXPECT_EQ(result.snapshot->plan->frameCount, 14);
    EXPECT_EQ(result.snapshot->generation, 5u);
    ASSERT_EQ(result.snapshot->layers.size(), 1u);
    EXPECT_EQ(result.snapshot->layers[0].frame->position(), 8);
    EXPECT_DOUBLE_EQ(result.snapshot->layers[0].opacity, 0.6);
    result.snapshot.reset();
    EXPECT_TRUE(held.expired());
}

TEST(MultithreadedRendering, ImmutablePlanAndDiagnosticsHaveIndependentOwnership) {
    renderer::RenderRequest r;
    r.blank = true;
    r.immutablePlan = std::make_shared<CompositionPlan>();
    auto result = RenderSnapshotBuilder::build(r, 3, 9);
    ASSERT_TRUE(result);
    EXPECT_EQ(result.snapshot->plan, r.immutablePlan);
    CompositionPlan other;
    std::vector<std::string> diagnostics;
    r.diagnostics = &diagnostics;
    r.plan = &other;
    r.targetFrame = -1;
    r.layers.push_back({{}, {}, {}, 0, std::numeric_limits<double>::quiet_NaN()});
    auto invalid = RenderSnapshotBuilder::build(r, 4, 9);
    EXPECT_FALSE(invalid);
    EXPECT_GE(invalid.diagnostics.size(), 3u);
    EXPECT_TRUE(diagnostics.empty());
}

TEST(MultithreadedRendering, PlaybackUsesClockAndExpiresAcrossGenerations) {
    FrameScheduler scheduler(3, FramePolicy{10ms});
    scheduler.advance(1, 100ms);
    auto late = request(1, FrameSource::Playback);
    late.presentation = 89ms;
    scheduler.submit(late);
    auto future = request(2, FrameSource::Playback);
    future.presentation = 130ms;
    scheduler.submit(future);
    EXPECT_FALSE(scheduler.next());
    scheduler.advance(1, 130ms);
    auto due = scheduler.next();
    ASSERT_TRUE(due);
    EXPECT_EQ(due->snapshot->requestId, 2u);
    scheduler.submit(request(3));
    scheduler.advance(2, 0ms);
    EXPECT_EQ(scheduler.status(2), FrameStatus::Expired);
    scheduler.finish(2);
    auto dropped = scheduler.takeDropped();
    ASSERT_EQ(dropped.size(), 2u);
    EXPECT_EQ(dropped[0].result.requestId, 1u);
    EXPECT_EQ(dropped[1].result.requestId, 3u);
    EXPECT_TRUE(scheduler.empty());
}

TEST(MultithreadedRendering, ScrubMergesOnlySameTargetAndExportsRemainFifo) {
    FrameScheduler scheduler(4);
    scheduler.submit(request(1, FrameSource::Cache));
    scheduler.submit(request(2, FrameSource::Export));
    auto other = request(3);
    other.target = 9;
    scheduler.submit(other);
    scheduler.submit(request(4));
    EXPECT_EQ(scheduler.submit(request(5, FrameSource::Export)), Admission::Full);
    EXPECT_EQ(scheduler.submit(request(6, FrameSource::Scrub)), Admission::Accepted);
    EXPECT_EQ(scheduler.submit(other), Admission::Duplicate);
    auto dropped = scheduler.takeDropped();
    ASSERT_EQ(dropped.size(), 1u);
    EXPECT_EQ(dropped.front().result.requestId, 4u);
    ASSERT_TRUE(scheduler.cancel(3));
    EXPECT_EQ(scheduler.submit(request(5, FrameSource::Export)), Admission::Accepted);
    for (auto id : {2u, 6u, 5u, 1u}) {
        auto next = scheduler.next();
        ASSERT_TRUE(next);
        EXPECT_EQ(next->snapshot->requestId, id);
        scheduler.finish(id);
    }
    scheduler.stop();
    EXPECT_EQ(scheduler.submit(request(7)), Admission::Stopped);
}

TEST(MultithreadedRendering, CancellationWaitsForEveryPointAndIgnoresLateCompletions) {
    FramePipeline pipeline(1);
    auto& frame = pipeline.acquire(request(1));
    auto id = frame.id;
    std::promise<void> a, b;
    pipeline.record({id,0,false,{1,a.get_future().share()},Clock::now()});
    pipeline.record({id,1,true,{2,b.get_future().share()},Clock::now()});
    frame.published = true;
    pipeline.cancel(id);
    size_t deliveries = 0;
    auto receive = [&](Delivery d) {
        EXPECT_FALSE(pipeline.available());
        EXPECT_EQ(pipeline.find(id), &frame);
        EXPECT_EQ(d.result.status, FrameStatus::Cancelled);
        EXPECT_EQ(d.result.batches.size(), 2u);
        ++deliveries;
    };
    pipeline.update(id,0,BatchState::Completed,Clock::now());
    b.set_value();
    pipeline.update(id,1,BatchState::Completed,Clock::now());
    pipeline.drain(receive);
    EXPECT_FALSE(pipeline.available());
    EXPECT_EQ(deliveries, 0u);
    a.set_value();
    pipeline.update(id,0,BatchState::Completed,Clock::now());
    pipeline.drain(receive);
    ASSERT_EQ(deliveries, 1u);
    EXPECT_TRUE(pipeline.available());
    auto& next = pipeline.acquire(request(2));
    EXPECT_NE(id.instance, next.id.instance);
    EXPECT_NE(id.generation, next.id.generation);
    pipeline.update(id,0,BatchState::Failed,Clock::now());
    EXPECT_EQ(next.status, FrameStatus::Succeeded);
    EXPECT_FALSE(pipeline.available());
}

class MultithreadedDevice : public testing::Test {
protected:
    ThreadManager manager;
    RenderThread thread{manager, 42};
    FrameConfig config;

    void SetUp() override {
        manager.start(ThreadConfig{4});
        config.driver.enableValidation = std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr;
    }
    void TearDown() override {
        thread.stop();
        EXPECT_TRUE(manager.shutdown().empty());
    }
    std::future<FrameCompletion> submit(uint64_t id, FrameSource source = FrameSource::Export) {
        auto result = std::make_shared<std::promise<FrameCompletion>>();
        FrameRequest r{snapshot(id), [this, result](FrameCompletion value) {
            EXPECT_TRUE(thread.isCurrentThread());
            result->set_value(std::move(value));
        }, source};
        EXPECT_EQ(thread.submit(std::move(r)), Admission::Accepted);
        return result->get_future();
    }
};

TEST_F(MultithreadedDevice, TwoThreadsAndTwoBatchesPreserveLayerOrderAndOutputLease) {
    hw::Buffer a, b, c;
    hw::Texture texture;
    auto output = std::make_shared<hw::Bytes>();
    auto data = std::make_shared<hw::Bytes>(16, std::byte{77});
    thread.startFrames([&](const RenderSnapshot&, FrameId) {
        FramePlan plan;
        plan.batches.resize(2);
        plan.batches[0].uploads.push_back({a, data});
        plan.batches[0].passes.push_back({12,{
            [&](auto&, auto& builder, auto) { builder.copy(hw::CopyBuffer{a,b,16}); },
            [&](auto&, auto& builder, auto) { builder.copy(hw::CopyBuffer{b,c,16}); }
        }});
        plan.batches[1].passes.push_back({13,{
            [&](auto&, auto& builder, auto) {
                builder.copy(rc::BufferToTexture{{c,texture,hw::Format::RGBA8,{{2,2,1}}}});
            }
        }});
        plan.batches[1].readbacks.push_back({c,output,16});
        plan.output.texture = texture;
        return plan;
    },config);
    auto threads = manager.snapshot();
    ASSERT_EQ(threads.size(), 2u);
    EXPECT_NE(threads[0].status.id, threads[1].status.id);
    EXPECT_THROW(thread.driver(), std::logic_error);
    thread.postSync([&] {
        auto& api = thread.driver();
        auto usage = hw::Usage::CopyDst | hw::Usage::CopySrc;
        a = api.createBuffer({16,usage});
        b = api.createBuffer({16,usage});
        c = api.createBuffer({16,usage});
        texture = api.createTexture({{2,2,1},hw::Format::RGBA8,usage});
        api.submit();
    });
    auto result = submit(1).get();
    EXPECT_EQ(result.status, FrameStatus::Succeeded);
    ASSERT_EQ(result.batches.size(), 2u);
    EXPECT_FALSE(result.batches[0].last);
    EXPECT_TRUE(result.batches[1].last);
    EXPECT_EQ(result.batches[1].state, BatchState::Completed);
    EXPECT_TRUE(result.batches[0].submitted);
    EXPECT_TRUE(result.batches[1].point.ready());
    EXPECT_EQ(*output, *data);
    EXPECT_EQ(result.output.texture, texture);
    EXPECT_FALSE(result.statistics.gpu);
    EXPECT_EQ(thread.statistics().exports.count,1u);
    thread.postSync([&] {
        auto& api = thread.driver();
        EXPECT_THROW(api.destroy(texture), std::logic_error);
        result.output = {};
        api.destroy(texture);
        api.destroy(a);
        api.destroy(b);
        api.destroy(c);
        api.submit();
    });
}

TEST_F(MultithreadedDevice, ControlQueueResponsiveWhileWorkerBlockedAndStaleResultDiscarded) {
    config.maxInFlight = 1;
    config.capacity = 1;
    std::promise<void> entered, release;
    auto gate = release.get_future().share();
    thread.startFrames([&](const RenderSnapshot& s, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        if (s.requestId == 1) plan.batches.front().passes.push_back({0,{
            [&](auto&, auto&, auto) { entered.set_value(); gate.wait(); }
        }});
        return plan;
    }, config);
    auto old = submit(1,FrameSource::Playback);
    auto status = entered.get_future().wait_for(3s);
    auto next = submit(2);
    EXPECT_EQ(thread.submit(request(3,FrameSource::Export)), Admission::Full);
    std::vector<int> events;
    thread.post([&] { events.push_back(1); });
    thread.postSync([&] { events.push_back(2); });
    thread.advance(2,0ms);
    release.set_value();
    EXPECT_EQ(status, std::future_status::ready);
    EXPECT_EQ(events,(std::vector<int>{1,2}));
    auto expired = old.get();
    EXPECT_EQ(expired.status,FrameStatus::Expired);
    EXPECT_TRUE(expired.batches.empty());
    EXPECT_EQ(next.get().status,FrameStatus::Succeeded);
}

TEST_F(MultithreadedDevice, EarlierExportRemainsFirstEvenWhenLaterBuildFinishesFirst) {
    std::promise<void> first, second, release;
    auto gate = release.get_future().share();
    thread.startFrames([&](const RenderSnapshot&, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        plan.batches.front().passes.push_back({0,{
            [&](const auto& s, auto&, auto) {
                if (s.requestId == 1) { first.set_value(); gate.wait(); }
                else second.set_value();
            }
        }});
        return plan;
    },config);
    auto a = submit(1);
    auto firstStarted = first.get_future().wait_for(3s);
    auto b = submit(2,FrameSource::Refresh);
    auto secondFinished = second.get_future().wait_for(3s);
    EXPECT_EQ(b.wait_for(0s),std::future_status::timeout);
    release.set_value();
    EXPECT_EQ(firstStarted,std::future_status::ready);
    EXPECT_EQ(secondFinished,std::future_status::ready);
    auto firstResult = a.get();
    auto secondResult = b.get();
    ASSERT_EQ(firstResult.batches.size(),1u);
    ASSERT_EQ(secondResult.batches.size(),1u);
    EXPECT_LT(firstResult.batches.front().point.value, secondResult.batches.front().point.value);
    EXPECT_EQ(thread.statistics().preview.count,1u);
}

TEST_F(MultithreadedDevice, PartialPublishFailureRetainsEarlierPointAndAllowsAnotherFrame) {
    thread.startFrames([](const RenderSnapshot& s, FrameId) {
        FramePlan plan;
        plan.batches.resize(s.requestId == 1 ? 2 : 1);
        if (s.requestId == 1) plan.batches.back().readbacks.push_back({});
        return plan;
    },config);
    auto failed = submit(1).get();
    EXPECT_EQ(failed.status,FrameStatus::Failed);
    EXPECT_FALSE(failed.diagnostics.empty());
    ASSERT_EQ(failed.batches.size(),1u);
    EXPECT_TRUE(failed.batches.front().point.ready());
    EXPECT_EQ(failed.batches.front().state,BatchState::Completed);
    EXPECT_FALSE(failed.batches.front().last);
    EXPECT_EQ(submit(2).get().status,FrameStatus::Succeeded);
}

TEST_F(MultithreadedDevice, BackendFailureIsReportedAfterAbortingBatch) {
    hw::Buffer buffer;
    thread.startFrames([&](const RenderSnapshot&, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        plan.batches[0].uploads.push_back({buffer, std::make_shared<hw::Bytes>(64)});
        return plan;
    },config);
    thread.postSync([&] {
        buffer = thread.driver().createBuffer({8,hw::Usage::CopyDst});
        thread.driver().submit();
    });
    auto failed = submit(1).get();
    ASSERT_EQ(failed.batches.size(),1u);
    EXPECT_EQ(failed.status,FrameStatus::Failed);
    EXPECT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.batches.front().state,BatchState::Failed);
    EXPECT_TRUE(failed.batches.front().point.ready());
}

TEST_F(MultithreadedDevice, CancelAndShutdownNotifyExactlyOnceAndDrainExports) {
    config.maxInFlight = 1;
    std::promise<void> entered;
    thread.startFrames([&](const RenderSnapshot&, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        plan.batches.front().passes.push_back({0,{
            [&](const auto& s, auto&, std::stop_token stop) {
                if (s.requestId != 1) return;
                std::promise<void> cancelled;
                std::stop_callback wake(stop, [&] { cancelled.set_value(); });
                entered.set_value();
                cancelled.get_future().wait_for(3s);
            }
        }});
        return plan;
    },config);
    auto active = submit(1);
    ASSERT_EQ(entered.get_future().wait_for(3s),std::future_status::ready);
    auto queued = submit(2, FrameSource::Cache);
    auto pending = submit(3);
    EXPECT_TRUE(thread.cancel(2));
    EXPECT_TRUE(thread.cancel(1));
    thread.stop();
    EXPECT_EQ(active.get().status,FrameStatus::Cancelled);
    EXPECT_EQ(queued.get().status,FrameStatus::Cancelled);
    EXPECT_EQ(pending.get().status,FrameStatus::Succeeded);
    EXPECT_EQ(thread.submit(request(4)),Admission::Stopped);
    EXPECT_TRUE(manager.snapshot().empty());
    EXPECT_FALSE(thread.takeException());
}

TEST_F(MultithreadedDevice, WorkerAndReceiverFailuresDoNotStrandOtherFrames) {
    thread.startFrames([](const RenderSnapshot& s, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        if (s.requestId == 1) plan.batches[0].passes.push_back({1,{
            [](auto&, auto&, auto) { throw std::runtime_error("layer failed"); }
        }});
        return plan;
    },config);
    auto failed = submit(1).get();
    EXPECT_EQ(failed.status,FrameStatus::Failed);
    EXPECT_TRUE(failed.batches.empty());
    ASSERT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.diagnostics.front(),"layer failed");
    auto r = request(2,FrameSource::Export);
    r.receive = [](auto) { throw std::runtime_error("receiver"); };
    EXPECT_EQ(thread.submit(r), Admission::Accepted);
    EXPECT_EQ(submit(3).get().status,FrameStatus::Succeeded);
    EXPECT_TRUE(thread.takeException());
    EXPECT_TRUE(manager.shutdown().empty());
    EXPECT_FALSE(thread.isRunning());
}

TEST_F(MultithreadedDevice, ReplayFreesCpuRingBeforeCompletionAndAllowsRestart) {
    config.driver.commandCapacity = 1;
    auto planner = [](const RenderSnapshot&, FrameId) {
        FramePlan plan;
        plan.batches.resize(1);
        return plan;
    };
    thread.startFrames(planner, config);
    std::promise<void> submitted, release, published;
    auto gate = release.get_future().share();
    hw::Completion first;
    thread.postSync([&] {
        first = thread.driver().submit({{}, {}, [&] {
            submitted.set_value();
            gate.wait_for(5s);
        }});
    });
    auto started = submitted.get_future().wait_for(3s);
    thread.post([&] {
        thread.driver().submit();
        published.set_value();
    });
    auto refilled = published.get_future().wait_for(3s);
    bool early = first.ready();
    release.set_value();
    first.wait();
    thread.stop();
    EXPECT_EQ(started, std::future_status::ready);
    EXPECT_EQ(refilled, std::future_status::ready);
    EXPECT_FALSE(early);
    thread.startFrames(planner, config);
    EXPECT_EQ(submit(1).get().status, FrameStatus::Succeeded);
}

TEST_F(MultithreadedDevice, ManagerShutdownStopsClockAndDrainsFifo) {
    thread.start();
    int calls = 0;
    for (int i = 0; i < 20; ++i) thread.post([&] { ++calls; });
    EXPECT_TRUE(manager.shutdown().empty());
    EXPECT_EQ(calls, 20);
    EXPECT_FALSE(thread.isRunning());
}

} // namespace
} // namespace heisenberg::MultithreadedRendering
