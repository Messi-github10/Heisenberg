#include <RenderEngine/RenderGraph/GraphBuilder/GraphBuilder.hpp>
#include <RenderEngine/RenderGraph/GraphCompiler/GraphCompiler.hpp>
#include <RenderEngine/RenderGraph/GraphCompiler/GraphPlanCache.hpp>
#include <gtest/gtest.h>
#include <array>
#include <RenderEngine/RenderGraph/BarrierPlanner/BarrierPlanner.hpp>

#ifdef VK_VERSION_1_0
#error Native headers leaked into RenderGraph
#endif

using namespace heisenberg;
namespace rg = heisenberg::RenderGraph;
namespace hw = heisenberg::RenderHardwareInterface;

namespace {
hw::TextureDescriptor image() {
    return {{32,32,1},hw::Format::RGBA8,hw::Usage::Storage | hw::Usage::Sampled,1,false};
}
}

TEST(RenderGraphCore, CullsUnusedPassesAndCachesStructuralPlan) {
    rg::GraphBuilder graph;
    auto input=graph.import("input",image());
    auto used=graph.create("used",image());
    auto unused=graph.create("unused",image());
    auto first=graph.addPass({"first"});
    first.read(input);
    used = first.write(used);
    auto ignored=graph.addPass({"ignored"});
    ignored.write(unused);
    graph.output(used);
    rg::GraphPlanCache cache;
    auto plan=cache.get(graph.graph());
    ASSERT_EQ(plan->order.size(),1u);
    EXPECT_EQ(plan->order.front().descriptor.name,"first");
    rg::GraphBuilder same;
    auto sameInput=same.import("input",image());
    auto sameUsed=same.create("used",image());
    auto sameUnused=same.create("unused",image());
    auto sameFirst=same.addPass({"first"},[](auto&,auto&) {});
    sameFirst.read(sameInput);
    sameUsed = sameFirst.write(sameUsed);
    sameUnused = same.addPass({"ignored"}).write(sameUnused);
    same.output(sameUsed);
    EXPECT_EQ(cache.get(same.graph()),plan);
    same.output(sameUnused);
    EXPECT_EQ(cache.get(same.graph())->order.size(),2u);
    EXPECT_EQ(cache.size(),2u);
    cache.invalidate(graph.graph());
    EXPECT_EQ(cache.size(),1u);
    EXPECT_THROW(same.output(input),std::invalid_argument);
}

TEST(RenderGraphCore, RejectsUndefinedReadAndInvalidRange) {
    rg::GraphBuilder graph;
    auto imageHandle=graph.create("source",image());
    auto read=graph.addPass({"read"});
    read.read(imageHandle);
    graph.output(imageHandle);
    EXPECT_THROW(rg::GraphCompiler::compile(graph.graph()),rg::GraphError);

    rg::GraphBuilder badRange;
    auto b=badRange.create("buffer",hw::BufferDescriptor{16,hw::Usage::Storage});
    auto write=badRange.addPass({"write"});
    badRange.output(write.write(b,hw::Access::ComputeWrite,{12,8}));
    EXPECT_THROW(rg::GraphCompiler::compile(badRange.graph()),rg::GraphError);
}

TEST(RenderGraphCore, AliasesCompatibleNonOverlappingResources) {
    rg::GraphBuilder graph;
    auto first=graph.create("first",image());
    auto second=graph.create("second",image());
    auto a=graph.addPass({"side-effect-a",rg::PassType::Compute,true});
    auto av=a.write(first);
    auto b=graph.addPass({"side-effect-b",rg::PassType::Compute,true});
    b.after(a.id());
    auto bv=b.write(second);
    graph.output(bv);
    auto plan=rg::GraphCompiler::compile(graph.graph());
    ASSERT_EQ(plan->order.size(),2u);
    EXPECT_EQ(plan->allocation.lifetimes[graph.graph().index(av)].slot,
              plan->allocation.lifetimes[graph.graph().index(bv)].slot);
    EXPECT_LT(plan->allocation.transientBytes,plan->allocation.unaliasedBytes);
    ASSERT_EQ(plan->barriers.steps[1].before.size(),1u);
    EXPECT_EQ(plan->barriers.steps[1].before.front().hazard,rg::Hazard::Alias);
}

TEST(RenderGraphCore, ChecksInPlaceVersioningAndCycles) {
    rg::GraphBuilder graph;
    auto buffer=graph.import("history",hw::BufferDescriptor{16,hw::Usage::Storage}, {},true);
    auto update=graph.addPass({"update"});
    auto v1=update.readWrite(buffer);
    graph.output(v1);
    auto plan=rg::GraphCompiler::compile(graph.graph());
    EXPECT_EQ(plan->allocation.lifetimes[graph.graph().index(buffer)].slot,
              plan->allocation.lifetimes[graph.graph().index(v1)].slot);

    rg::GraphBuilder cyclic;
    auto a=cyclic.addPass({"a"});
    auto b=cyclic.addPass({"b"});
    a.after(b.id());
    b.after(a.id());
    EXPECT_THROW(rg::GraphCompiler::compile(cyclic.graph()),rg::GraphError);
}

TEST(RenderGraphCore, OrdersOldVersionReadersBeforeDestructiveUpdate) {
    rg::GraphBuilder graph;
    auto history = graph.persistent("history",image());
    auto update = graph.addPass({"update"});
    auto next = update.readWrite(history);
    auto scope = graph.addPass({"scope",rg::PassType::Compute,true});
    scope.read(history);
    graph.addPass({"unused"}).read(history);
    auto plan = rg::GraphCompiler::compile(graph.graph());
    ASSERT_EQ(plan->order.size(),2u);
    EXPECT_EQ(plan->order.front().id,scope.id());
    EXPECT_EQ(plan->order.back().id,update.id());
    ASSERT_EQ(plan->barriers.steps[1].before.size(),1u);
    EXPECT_EQ(plan->barriers.steps[1].before.front().hazard,rg::Hazard::WAR);
    graph.output(next);
    graph.output(history);
    EXPECT_THROW(rg::GraphCompiler::compile(graph.graph()),rg::GraphError);
}

TEST(RenderGraphCore, TracksOverlappingBytesAndUntouchedFragments) {
    using enum hw::Access;
    rg::GraphBuilder graph;
    auto h = graph.import("external",hw::BufferDescriptor{32,hw::Usage::Storage});
    auto v1 = graph.addPass({"write"}).write(h);
    graph.addPass({"read",rg::PassType::Compute,true}).read(v1,ComputeRead,{4,8});
    graph.addPass({"repeat",rg::PassType::Compute,true}).read(v1,ComputeRead,{4,8});
    graph.addPass({"overwrite"}).write(v1,ComputeWrite,{8,16});
    auto plan = rg::GraphCompiler::compile(graph.graph());
    const auto& steps = plan->barriers.steps;
    ASSERT_EQ(steps.size(),4u);
    ASSERT_EQ(steps[1].before.size(),1u);
    EXPECT_EQ(steps[1].before.front().hazard,rg::Hazard::RAW);
    EXPECT_TRUE(steps[2].before.empty());
    ASSERT_EQ(steps[3].before.size(),2u);
    EXPECT_EQ(steps[3].before[0].hazard,rg::Hazard::WAR);
    EXPECT_EQ(steps[3].before[0].range,(rg::Range{8,4}));
    EXPECT_EQ(steps[3].before[1].hazard,rg::Hazard::WAW);
    EXPECT_EQ(steps[3].before[1].range,(rg::Range{12,12}));
    std::array<rg::BoundaryState,1> states{{{TransferWrite,TransferRead}}};
    auto resolved = rg::BarrierPlanner::resolve(plan->barriers,states);
    EXPECT_FALSE(resolved.front().before.empty());
    EXPECT_FALSE(resolved.back().after.empty());
    EXPECT_TRUE(steps.front().before.empty());
}

TEST(RenderGraphCore, PreservesBoundaryTransitionsForPassThroughImports) {
    rg::GraphBuilder graph;
    auto resource = graph.import("passthrough",hw::BufferDescriptor{32,hw::Usage::Storage});
    graph.output(resource);
    auto plan = rg::GraphCompiler::compile(graph.graph());
    ASSERT_EQ(plan->order.size(),0u);
    ASSERT_EQ(plan->barriers.untouched.size(),1u);
    EXPECT_EQ(plan->barriers.untouched.front().second,(rg::Range{0,32}));
    std::array<rg::BoundaryState,1> states{{
        {hw::Access::TransferWrite,hw::Access::ComputeRead}}};
    auto resolved = rg::BarrierPlanner::resolve(plan->barriers,states);
    ASSERT_EQ(resolved.size(),1u);
    ASSERT_EQ(resolved.front().after.size(),1u);
    EXPECT_EQ(resolved.front().after.front().before,hw::Access::TransferWrite);
    EXPECT_EQ(resolved.front().after.front().after,hw::Access::ComputeRead);
}

TEST(RenderGraphCore, ChecksMipInitializationUsageAndParameterLayout) {
    auto spec = image();
    spec.levels = 3;
    rg::GraphBuilder graph;
    auto v1 = graph.addPass({"mip"}).write(graph.create("image",spec),hw::Access::ComputeWrite,{1,1});
    auto reader = graph.addPass({"read",rg::PassType::Compute,true});
    reader.read(v1,hw::Access::ComputeRead,{1,1});
    auto plan = rg::GraphCompiler::compile(graph.graph());
    ASSERT_EQ(plan->order.size(),2u);
    EXPECT_EQ(plan->barriers.steps[1].before.at(0).range,(rg::Range{1,1}));
    reader.read(v1,hw::Access::ComputeRead,{0,1});
    EXPECT_THROW(rg::GraphCompiler::compile(graph.graph()),rg::GraphError);
    rg::GraphBuilder copy;
    copy.addPass({"copy",rg::PassType::Copy}).read(copy.import("input",spec),hw::Access::TransferRead);
    EXPECT_THROW(rg::GraphCompiler::compile(copy.graph()),rg::GraphError);
    rg::GraphBuilder invalid;
    invalid.addPass({"layout",rg::PassType::Compute,false,"",{},3});
    EXPECT_THROW(rg::GraphCompiler::compile(invalid.graph()),rg::GraphError);
}

TEST(RenderGraphCore, SharesBranchesAndRetainsOutputsThroughHandoff) {
    rg::GraphBuilder graph;
    auto shared = graph.addPass({"blend"}).write(graph.create("canvas",image()));
    auto preview = graph.addPass({"preview"});
    preview.read(shared);
    auto display = preview.write(shared);
    auto encode = graph.addPass({"export"});
    encode.read(shared);
    auto external = graph.import("encoder",image(),{},false);
    encode.write(external);
    graph.output(display);
    auto plan = rg::GraphCompiler::compile(graph.graph());
    ASSERT_EQ(plan->order.size(),3u);
    EXPECT_EQ(plan->order[1].id,preview.id());
    EXPECT_EQ(plan->order[2].id,encode.id());
    auto& lives = plan->allocation.lifetimes;
    EXPECT_EQ(lives[graph.graph().index(display)].last,3u);
    EXPECT_NE(lives[graph.graph().index(shared)].slot,lives[graph.graph().index(display)].slot);
}
