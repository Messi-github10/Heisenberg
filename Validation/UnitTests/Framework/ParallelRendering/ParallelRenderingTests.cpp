#include <RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp>
#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshotBuilder.hpp>
#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/ParallelCommandBuilder.hpp>
#include <RenderEngine/ParallelRendering/ParallelPreparation/ParallelPreparation.hpp>
#include <gtest/gtest.h>

#ifdef VK_VERSION_1_0
#error Native GPU headers leaked into CPU frame preparation
#endif

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>

namespace heisenberg::ParallelRendering {
namespace {
using namespace std::chrono_literals;

mt::Snapshot blank(uint64_t id = 1) {
    renderer::RenderRequest request;
    request.blank = true;
    return mt::RenderSnapshotBuilder::build(request,id,1).snapshot;
}

mt::Snapshot picture(uint64_t id, std::shared_ptr<const CompositionPlan> plan, bool strict = false) {
    renderer::RenderRequest request;
    request.immutablePlan = std::move(plan);
    request.strict = strict;
    auto image = std::shared_ptr<AVFrame>(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    image->width = 960;
    image->height = 1080;
    image->sample_aspect_ratio = {2,1};
    request.layers.push_back({VideoFrame::wrap(image),"track","clip",5,0.1});
    return mt::RenderSnapshotBuilder::build(request,id,1).snapshot;
}

std::shared_ptr<CompositionPlan> composition() {
    auto plan = std::make_shared<CompositionPlan>();
    auto& track = plan->tracks.emplace_back();
    track.id = "track";
    auto& clip = track.clips.emplace_back();
    clip.id = "clip";
    auto& visual = clip.visualSnapshot;
    visual.opacityTrack = KeyframeTrackPayload{JsonValue::parse(
        R"({"keyframes":[{"frame":0,"value":0.2},{"frame":10,"value":0.8}]})")};
    visual.blendMode = "multiply";
    visual.transform.flipHorizontal = true;
    visual.transform.rotationX = 10;
    return plan;
}

TEST(ParallelRendering, WeightedRangesCoverEveryItemOnceWithinBudget) {
    auto snapshot = blank();
    std::vector<WorkItem> items;
    EXPECT_TRUE(WorkPartitioner::plan(*snapshot,items,4).partitions.empty());
    for (size_t i = 0; i < 128; ++i) {
        LayerWork work;
        work.cost = i%7 ? 1 : 15;
        items.push_back({i/5, 12, work});
        auto plan = WorkPartitioner::plan(*snapshot,items,8,{3,6,5});
        EXPECT_LE(plan.partitions.size(),5u);
        size_t cursor = 0, slot = 0;
        uint64_t sum = 0;
        for (auto& p : plan.partitions) {
            EXPECT_EQ(p.resultSlot, slot);
            EXPECT_EQ(p.index, slot++);
            EXPECT_EQ(cursor, p.begin);
            ASSERT_LT(p.begin,p.end);
            ASSERT_LE(p.end,items.size());
            uint64_t cost = 0;
            while (cursor < p.end) cost += items[cursor++].work.cost;
            EXPECT_EQ(p.cost,cost);
            sum += cost;
        }
        EXPECT_EQ(sum,plan.totalCost);
        EXPECT_EQ(cursor,items.size());
    }
    EXPECT_TRUE(WorkPartitioner::plan(*snapshot,items,1).serial);
    EXPECT_EQ(WorkPartitioner::plan(*snapshot,items,2).partitions.size(),2u);
    EXPECT_THROW(WorkPartitioner::plan(*snapshot,items,3,{0,0,3}),std::invalid_argument);
    items[0].work.layer = 0;
    EXPECT_THROW(WorkPartitioner::plan(*snapshot,items,3),std::out_of_range);
}

TEST(ParallelRendering, SmallWorkRunsInlineAndMergesAdjacentItemsByPassOrdinal) {
    RenderTaskContext ctx;
    ctx.resources = std::make_shared<hw::HandleAllocator>();
    ctx.snapshot = blank();
    std::vector<size_t> order;
    LayerWork work;
    work.record = [&](const auto& c) { order.push_back(c.prepared.order); };
    ctx.items = {{0,4,work},{0,4,work},{1,4,work}};
    ctx.partition(4);
    ASSERT_TRUE(ctx.plan.serial);
    RenderTaskGraph::runInline(ctx,Stage::PrepareAndBuild);
    EXPECT_EQ(order,(std::vector<size_t>{0,1,2}));
    ASSERT_EQ(ctx.results.size(),1u);
    ASSERT_EQ(ctx.results.front().size(),2u);
    EXPECT_EQ(ctx.results[0][1].commands.state(),rc::CommandList::State::Sealed);
}

TEST(ParallelRendering, SamplesAnimationAndDerivesPassImageRequirements) {
    RenderTaskContext ctx;
    ctx.resources = std::make_shared<hw::HandleAllocator>();
    auto plan = composition();
    ctx.snapshot = picture(1,plan);
    LayerWork layer;
    layer.layer = 0;
    layer.operation = {"filter",{{0,hw::BindingType::SampledImage},{1,hw::BindingType::StorageImage}},
                       {{0,hw::Access::ComputeRead},{1,hw::Access::ComputeWrite,hw::Format::RGBA8}}};
    layer.evaluate = [](auto&, PreparedLayer& out, auto) {
        out.output = {uint32_t(out.appearance.opacity * 640), 180, 1};
        out.parameters.resize(12);
    };
    ctx.items.push_back({0,42,layer});
    ctx.partition(2);
    RenderTaskGraph::runInline(ctx,Stage::Prepare);
    auto& result = ctx.prepared.front();
    EXPECT_DOUBLE_EQ(result.appearance.opacity,0.5);
    EXPECT_EQ(result.pass,42u);
    EXPECT_EQ(result.blendMode,BlendMode::Multiply);
    EXPECT_FLOAT_EQ(result.geometry.sourceX[0],-1);
    EXPECT_FLOAT_EQ(result.geometry.sourceX[2],1);
    EXPECT_FLOAT_EQ(result.geometry.sourceY[1],1);
    EXPECT_EQ(result.diagnostics.size(),1u);
    auto& req = result.requirements;
    EXPECT_EQ(req.pipeline,"filter");
    EXPECT_EQ(req.parameterBytes,12u);
    ASSERT_EQ(req.images.size(),2u);
    EXPECT_EQ(req.images[0].extent.width,960u);
    EXPECT_EQ(req.images[0].usage,hw::Usage::Sampled);
    EXPECT_EQ(req.images[1].extent.width,320u);
    EXPECT_EQ(req.images[1].format,hw::Format::RGBA8);
    ctx.snapshot = picture(2,plan,true);
    EXPECT_THROW(RenderTaskGraph::runInline(ctx,Stage::Prepare),std::invalid_argument);
}

TEST(ParallelRendering, RejectsConflictingOrMissingImageSlots) {
    OperatorDescriptor op{"test",{{1,hw::BindingType::SampledImage}},{{1,hw::Access::ComputeWrite}}};
    auto extract = [&] { return PassRequirements::extract(op, {}, {}, hw::Format::RGBA8, 0); };
    EXPECT_THROW(extract(),std::invalid_argument);
    op.images.front().access = hw::Access::ComputeRead;
    op.images.front().slot = 3;
    EXPECT_THROW(extract(),std::invalid_argument);
    op.images.front().slot = 1;
    op.layout.push_back({1,hw::BindingType::StorageImage});
    EXPECT_THROW(extract(),std::invalid_argument);
}

TEST(ParallelRendering, FailedOrCancelledPartitionPublishesNoPartialLists) {
    RenderTaskContext ctx;
    ctx.resources = std::make_shared<hw::HandleAllocator>();
    ctx.snapshot = blank();
    LayerWork work;
    work.record = [](auto&) {};
    ctx.items = {{0,1,work},{1,2,work}};
    ctx.partition(1);
    ctx.items[1].work.record = [](auto&) { throw std::logic_error("invalid pass"); };
    auto part = ctx.plan.partitions.front();
    EXPECT_THROW(ParallelCommandBuilder::build(ctx,part),std::logic_error);
    EXPECT_TRUE(ctx.results[0].empty());
    std::stop_source cancel;
    ctx.stop = cancel.get_token();
    ctx.items[1].work.record = [&](auto&) { cancel.request_stop(); };
    EXPECT_FALSE(ParallelCommandBuilder::build(ctx,part));
    EXPECT_TRUE(ctx.results[0].empty());
}

class ParallelDevice : public testing::Test {
protected:
    ThreadManager threads;
    mt::RenderThread render{threads,81};
    void SetUp() override {
        ThreadConfig config;
        config.workerOverride = 4;
        threads.start(config);
    }
    void TearDown() override {
        render.stop();
        EXPECT_TRUE(threads.shutdown().empty());
    }
    void start(mt::Planner planner) {
        mt::FrameConfig config;
        config.driver.enableValidation = std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr;
        render.startFrames(std::move(planner), config);
    }
    std::future<mt::FrameCompletion> submit(mt::Snapshot input, mt::FrameSource source = mt::FrameSource::Export) {
        auto promise = std::make_shared<std::promise<mt::FrameCompletion>>();
        auto result = promise->get_future();
        auto status = render.submit({input, [promise](auto result) { promise->set_value(std::move(result)); }, source});
        EXPECT_EQ(status,mt::Admission::Accepted);
        return result;
    }
};

TEST_F(ParallelDevice, PreparationAndBuildOverlapAcrossIndependentBranches) {
    std::promise<void> firstBuilt;
    auto gate = firstBuilt.get_future().share();
    std::atomic_bool overlapped = false;
    start([&](auto&, auto) {
        mt::FramePlan plan;
        plan.policy = {0,1,2};
        auto& pass = plan.batches.emplace_back().passes.emplace_back();
        pass.pass = 11;
        LayerWork first;
        first.record = [&](auto& c) {
            EXPECT_FALSE(render.isCurrentThread());
            EXPECT_EQ(c.partition.index,0u);
            firstBuilt.set_value();
        };
        LayerWork second;
        second.evaluate = [&](auto&,auto&,auto) { overlapped = gate.wait_for(2s) == std::future_status::ready; };
        second.record = [](auto& c) { EXPECT_EQ(c.partition.index,1u); };
        pass.work = {first,second};
        return plan;
    });
    EXPECT_EQ(submit(blank()).get().status,mt::FrameStatus::Succeeded);
    EXPECT_TRUE(overlapped);
}

TEST_F(ParallelDevice, ReusesSamplerOnlyForTheSamePlanAndInlineCallbacksUseFrontend) {
    std::vector<std::shared_ptr<const PreparedClipAppearance>> samples;
    start([&](auto&,auto) {
        mt::FramePlan plan;
        LayerWork work;
        work.layer = 0;
        work.record = [&](auto& c) {
            EXPECT_TRUE(render.isCurrentThread());
            samples.push_back(c.prepared.sampler);
        };
        plan.batches.emplace_back().passes.push_back({1,{},{work}});
        return plan;
    });
    auto plan = composition();
    EXPECT_EQ(submit(picture(1,plan)).get().diagnostics.size(),1u);
    EXPECT_EQ(submit(picture(2,plan)).get().status,mt::FrameStatus::Succeeded);
    EXPECT_EQ(submit(picture(3,composition())).get().status,mt::FrameStatus::Succeeded);
    ASSERT_EQ(samples.size(),3u);
    ASSERT_TRUE(samples.front());
    EXPECT_EQ(samples[0],samples[1]);
    EXPECT_NE(samples[1],samples[2]);
}

TEST_F(ParallelDevice, DelayedBindingsAndInlineExecutionProduceIdenticalGpuResults) {
    hw::Buffer data;
    hw::Pipeline pipeline;
    auto output = std::make_shared<hw::Bytes>();
    std::atomic_int prepared = 0;
    int resolutions = 0;
    start([&](const auto& snapshot,auto) {
        mt::FramePlan plan;
        const bool serial = snapshot.requestId == 1;
        plan.policy = {serial ? 100u : 0u,1,4};
        plan.batches.resize(2);
        auto input = std::make_shared<hw::Bytes>(16);
        std::array<uint32_t,4> values{1,2,3,4};
        std::memcpy(input->data(),values.data(),16);
        plan.batches.front().uploads.push_back({data,input});
        plan.batches.back().readbacks.push_back({data,output,16});
        for (auto& batch : plan.batches) {
            mt::PassPlan pass{13};
            for (size_t i = 0; i < 2; ++i) {
                LayerWork item;
                item.operation = {"scale",{{0,hw::BindingType::StorageBuffer}}};
                item.evaluate = [&,serial](auto&, PreparedLayer& out, auto) {
                    EXPECT_EQ(render.isCurrentThread(),serial);
                    auto n = uint32_t(out.order);
                    std::array<uint32_t,3> params{2,n+1,4};
                    out.parameters.resize(sizeof(params));
                    std::memcpy(out.parameters.data(),params.data(),sizeof(params));
                    out.output = {4,1,1};
                    ++prepared;
                };
                pass.work.push_back(std::move(item));
            }
            batch.passes.push_back(std::move(pass));
        }
        plan.resolve = [&](auto layers, auto bindings) {
            EXPECT_TRUE(render.isCurrentThread());
            EXPECT_EQ(prepared.exchange(0),4);
            ++resolutions;
            for (size_t i = 0; i < layers.size(); ++i) {
                EXPECT_EQ(layers[i].order,i);
                EXPECT_EQ(layers[i].requirements.parameterBytes,12u);
                bindings[i] = {pipeline, {{0,hw::BufferRange{data,0,16}}}};
            }
        };
        return plan;
    });
    render.postSync([&] {
        auto& api = render.driver();
        std::ifstream shader(COMMAND_TEST_SPV, std::ios::binary | std::ios::ate);
        ASSERT_GT(shader.tellg(),0);
        hw::ProgramDescriptor program;
        program.code.resize(size_t(shader.tellg())/4);
        shader.seekg(0);
        shader.read(reinterpret_cast<char*>(program.code.data()),program.code.size()*4);
        program.bindings.push_back({0,hw::BindingType::StorageBuffer});
        program.pushConstantBytes = 12;
        program.localSize = {4,1,1};
        auto handle = api.createProgram(std::move(program));
        pipeline = api.createPipeline({handle});
        api.destroy(handle);
        data = api.createBuffer({16,hw::Usage::Storage | hw::Usage::CopySrc | hw::Usage::CopyDst});
        api.submit();
    });
    for (int id : {1,2}) {
        auto result = submit(blank(id)).get();
        ASSERT_EQ(result.status,mt::FrameStatus::Succeeded);
        ASSERT_EQ(result.batches.size(),2u);
        ASSERT_EQ(output->size(),16u);
        std::array<uint32_t,4> values{};
        std::memcpy(values.data(),output->data(),16);
        EXPECT_EQ(values,(std::array<uint32_t,4>{42,58,74,90}));
        output->clear();
    }
    EXPECT_EQ(resolutions,2);
    render.postSync([&] {
        auto& api = render.driver();
        api.destroy(data);
        api.destroy(pipeline);
        api.submit();
    });
}

TEST_F(ParallelDevice, PlaybackChangeDuringPreparationSkipsResolverAndBuild) {
    std::promise<void> entered, release;
    auto gate = release.get_future().share();
    std::atomic_int calls = 0;
    start([&](auto&,auto) {
        mt::FramePlan plan;
        LayerWork work;
        work.cost = 10;
        work.evaluate = [&](auto&,auto&,auto) { entered.set_value(); gate.wait_for(3s); };
        work.record = [&](auto&) { ++calls; };
        plan.batches.emplace_back().passes.push_back({0,{},{work}});
        plan.resolve = [&](auto,auto) { ++calls; };
        return plan;
    });
    auto done = submit(blank(),mt::FrameSource::Refresh);
    auto ready = entered.get_future().wait_for(2s);
    render.advance(2,0ms);
    release.set_value();
    auto result = done.get();
    EXPECT_EQ(ready,std::future_status::ready);
    EXPECT_EQ(result.status,mt::FrameStatus::Expired);
    EXPECT_TRUE(result.batches.empty());
    EXPECT_EQ(calls,0);
}

TEST_F(ParallelDevice, CancelInResolverNeverLaunchesBuildAndErrorsAreDelivered) {
    std::atomic_int builds = 0;
    start([&](const auto& s,auto) {
        mt::FramePlan plan;
        LayerWork work;
        work.cost = 8;
        work.record = [&](auto&) { ++builds; };
        plan.batches.emplace_back().passes.push_back({0,{},{work}});
        plan.resolve = [&,id = s.requestId](auto,auto) {
            if (id == 1) EXPECT_TRUE(render.cancel(id));
            if (id == 2) throw std::runtime_error("binding failed");
        };
        return plan;
    });
    EXPECT_EQ(submit(blank(1)).get().status,mt::FrameStatus::Cancelled);
    auto failed = submit(blank(2)).get();
    EXPECT_EQ(failed.status,mt::FrameStatus::Failed);
    ASSERT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.diagnostics.front(),"binding failed");
    EXPECT_TRUE(failed.batches.empty());
    EXPECT_EQ(submit(blank(3)).get().status,mt::FrameStatus::Succeeded);
    EXPECT_EQ(builds,1);
}

TEST_F(ParallelDevice, FailureReleasesSiblingPinsBeforeReportingAndPublishesNothing) {
    hw::Buffer src, dst;
    std::promise<void> recorded;
    auto gate = recorded.get_future().share();
    start([&](auto&,auto) {
        mt::FramePlan plan;
        plan.policy = {0,1,2};
        LayerWork good, bad;
        good.record = [&](const auto& c) {
            c.builder.copy(hw::CopyBuffer{src,dst,16});
            recorded.set_value();
        };
        bad.record = [&](const auto&) {
            EXPECT_EQ(gate.wait_for(2s), std::future_status::ready);
            throw std::runtime_error("recording failed");
        };
        plan.batches.emplace_back().passes.push_back({1,{},{good,bad}});
        return plan;
    });
    render.postSync([&] {
        auto& api = render.driver();
        src = api.createBuffer({16,hw::Usage::CopySrc});
        dst = api.createBuffer({16,hw::Usage::CopyDst});
        api.submit();
    });
    std::promise<void> delivered;
    auto done = delivered.get_future();
    auto admission = render.submit({blank(), [&](mt::FrameCompletion result) {
        EXPECT_EQ(result.status,mt::FrameStatus::Failed);
        EXPECT_TRUE(result.batches.empty());
        EXPECT_FALSE(render.driver().pinned(src.id()));
        EXPECT_FALSE(render.driver().pinned(dst.id()));
        delivered.set_value();
    }});
    ASSERT_EQ(admission,mt::Admission::Accepted);
    ASSERT_EQ(done.wait_for(5s),std::future_status::ready);
    render.postSync([&] {
        render.driver().destroy(src);
        render.driver().destroy(dst);
        render.driver().submit();
    });
}

} // namespace
} // namespace heisenberg::ParallelRendering
