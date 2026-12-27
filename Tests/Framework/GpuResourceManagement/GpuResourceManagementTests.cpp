#include <ResourceSystem/Pool/ReadbackPool.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#include <ResourceSystem/Streaming/ResourceStreaming.hpp>
#include <RenderEngine/RenderGraph/TransientAllocator/TransientAllocator.hpp>
#include <ResourceSystem/Lifetime/ExternalImageLease.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/Lifetime/DriverResourceRegistry.hpp>
#include <ResourceSystem/Budget/MemoryBudget.hpp>
#include <ResourceSystem/Memory/RingBuffer.hpp>
#include <gtest/gtest.h>
#include <array>
#include <numeric>

namespace heisenberg::resource::gpu {

#ifdef VK_VERSION_1_0
#error Native headers leaked through GPU resource management
#endif

namespace {
using hw::DriverResourceRegistry;
using RenderGraph::TransientResource;
using RenderGraph::TransientAllocator;
using RenderGraph::PassDependency;
using hw::Usage;
using hw::Access;
constexpr Usage transfers = Usage::CopySrc | Usage::CopyDst;

TEST(GpuResources, CommandAndConsumerReferencesDelayRecycling) {
    hw::HandleAllocator handles;
    auto id = handles.reserve<hw::Kind::Texture>();
    DriverResourceRegistry manager([&](auto key) { handles.recycle(key); });
    manager.add(id, std::make_shared<int>(42));
    auto consumer = manager.get<int>(id);
    EXPECT_THROW(manager.get<double>(id), std::invalid_argument);
    handles.close(id.id());
    manager.retire(id.id(), 5);
    EXPECT_FALSE(manager.contains(id.id()));
    manager.collect(4);
    EXPECT_EQ(handles.debug().recycled, 0u);
    manager.submitted(5);
    manager.collect(5);
    EXPECT_EQ(handles.debug().recycled, 0u);
    consumer.reset();
    manager.collect(6);
    EXPECT_EQ(handles.debug().recycled, 1u);
}

TEST(GpuResources, DeferredChildrenBeforeParents) {
    DeferredDeletionQueue queue;
    std::vector<int> order;
    queue.defer(1, [&] { return !order.empty(); }, [&] { order.push_back(2); });
    queue.defer(3, [] { return true; }, [&] { order.push_back(1); });
    queue.collect(2);
    EXPECT_TRUE(order.empty());
    queue.collect(3);
    EXPECT_EQ(order, (std::vector<int>{1,2}));
    EXPECT_EQ(queue.pending(), 0u);
}

TEST(GpuResources, ExternalLoanIdentityAndCompletion) {
    LoanId id{7,8,9};
    ExternalImageLease loan(id, 15);
    EXPECT_FALSE(loan.claim({7,8,8}));
    EXPECT_TRUE(loan.claim(id));
    EXPECT_FALSE(loan.claim(id));
    loan.submitted(42);
    EXPECT_FALSE(loan.release({7,9,9}, 42));
    EXPECT_FALSE(loan.release(id, 41));
    EXPECT_TRUE(loan.release(id, 42));
    EXPECT_FALSE(loan.release(id, 43));
    ExternalImageLease cancelled(id, 17);
    EXPECT_TRUE(cancelled.release(id, 0));
    EXPECT_FALSE(cancelled.claim(id));
}

TEST(GpuResources, AliasingNeedsDependencyAndSharedMemoryType) {
    hw::BufferDescriptor b{256, transfers};
    std::array<TransientResource, 5> requests{{
        {1,b,1,2,256,64,3}, {2,b,4,4,512,256,2}, {3,b,3,3,256,64,3},
        {4,b,5,5,256,64,1}, {5,b,6,6,256,64,3,false}
    }};
    std::array<PassDependency, 4> edges{{{1,2},{2,4},{4,5},{5,6}}};
    auto plan = TransientAllocator::plan(requests, edges);
    ASSERT_EQ(plan.switches.size(), 1u);
    EXPECT_EQ(plan.switches[0].previous, 1u);
    EXPECT_EQ(plan.switches[0].next, 2u);
    EXPECT_EQ(plan.groups[0].size, 512u);
    EXPECT_EQ(plan.groups[0].alignment, 256u);
    EXPECT_EQ(plan.groups[0].memoryTypes, 2u);
    EXPECT_EQ(plan.groups.size(), 4u);
    edges.back() = {5,1};
    EXPECT_THROW(TransientAllocator::plan(requests, edges), std::invalid_argument);
    EXPECT_THROW(TransientAllocator::plan(requests, {}), std::invalid_argument);
}

TEST(GpuResources, BudgetHysteresisAndSharedAttribution) {
    MemoryBudget budget;
    AllocationStats stats{{{1200,1000,970,500,400,2,8,true}},true};
    std::array<ExternalUsage,2> images{{{11,0,100},{11,0,100}}};
    std::array<Reclaimable,1> available{{{100,120}}};
    auto snapshot = budget.update(stats, available, images).front();
    EXPECT_EQ(snapshot.externalBytes, 100u);
    EXPECT_EQ(snapshot.stats.usage, 970u);
    EXPECT_EQ(snapshot.advice.pressure, Pressure::Critical);
    EXPECT_TRUE(snapshot.advice.reduceFrames);
    EXPECT_EQ(snapshot.advice.trimPool, 100u);
    EXPECT_EQ(snapshot.advice.evictCache, 120u);
    stats.heaps[0].usage = 750;
    EXPECT_FALSE(budget.update(stats, available)[0].advice.allowPrefetch);
    stats.heaps[0].usage = 700;
    EXPECT_TRUE(budget.update(stats, available)[0].advice.allowPrefetch);
    images[1].bytes = 99;
    EXPECT_THROW(budget.update(stats, available, images), std::invalid_argument);
}

TEST(GpuResources, PoolCompatibilityAndMipAccounting) {
    hw::TextureDescriptor t{{4,4,4}, hw::Format::RGBA8, transfers, 3};
    EXPECT_EQ(TexturePool::bytes(t), (64+8+1)*4);
    auto changed = t;
    changed.size.depth = 1;
    EXPECT_FALSE(TexturePool::compatible(t, changed));
    EXPECT_FALSE(BufferPool::compatible({128, transfers, 8}, {64, transfers, 16}));
    EXPECT_FALSE(BufferPool::compatible({128, transfers}, {64, transfers, 1, hw::HostAccess::Readback}));
}

class GpuResourcesDevice : public testing::Test {
protected:
    ThreadManager manager;
    std::unique_ptr<hw::DriverApi> api;
    void SetUp() override {
        manager.start(ThreadConfig{2});
        api = std::make_unique<hw::DriverApi>(manager, 11, hw::DriverConfig{
            std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr});
    }
    void TearDown() override {
        api.reset();
        EXPECT_TRUE(manager.shutdown().empty());
    }
};

TEST(GpuResources, ReadbackViewsPinSlotsAndFailedCreationDoesNotOccupyCapacity) {
    ReadbackPool<int> pool(1);
    EXPECT_THROW(pool.borrow([](int&) { throw std::runtime_error("init"); }), std::runtime_error);
    auto ticket = pool.borrow([](int& value) { value = 7; });
    auto view = ticket;
    ticket.reset();
    EXPECT_THROW(pool.borrow([](int&) {}), std::runtime_error);
    view.reset();
    EXPECT_EQ(*pool.borrow([](int& value) { value = 0; }), 7);
}

TEST_F(GpuResourcesDevice, PoolRegistrySharesOnlyWithinOneDriverAndExpiresOnTeardown) {
    PoolRegistry pools;
    auto first = pools.borrow(*api);
    auto second = pools.borrow(*api);
    EXPECT_EQ(&first.get(), &second.get());
    auto loan = first.get().buffer({128, transfers});
    auto point = api->submit();
    first.get().release(loan, point, Access::TransferWrite);
    point.wait();
    auto next = second.get().buffer({128, transfers});
    EXPECT_EQ(loan.handle, next.handle);
    second.get().release(next, api->submit(), Access::TransferRead);
    second.get().close();
    hw::DriverApi other(manager, 12);
    auto separate = pools.borrow(other);
    EXPECT_NE(&first.get(), &separate.get());
    api.reset();
    EXPECT_THROW(first.get(), std::logic_error);
    EXPECT_NO_THROW(separate.get());
}

TEST_F(GpuResourcesDevice, AllocationStatsAndDependentView) {
    auto sample = api->capabilities().readStats;
    auto count = [](const AllocationStats& s) {
        return std::accumulate(s.heaps.begin(), s.heaps.end(), uint64_t{},
            [](auto n, const auto& heap) { return n + heap.allocations; });
    };
    auto initial = sample(false);
    ASSERT_FALSE(initial.heaps.empty());
    auto t = api->createTexture({{64,64}, hw::Format::RGBA8, Usage::Sampled, 1, true});
    auto v = api->createView({t});
    auto b = api->createBuffer({4096, transfers, 256, hw::HostAccess::Upload, true});
    api->destroy(t);
    api->submit().wait();
    auto detailed = sample(true);
    EXPECT_TRUE(detailed.detailed);
    EXPECT_EQ(count(detailed), count(initial)+2);
    EXPECT_TRUE(api->debug().live.contains(t.id()));
    api->destroy(v);
    api->destroy(b);
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
    EXPECT_EQ(count(sample(false)), count(initial));
}

TEST_F(GpuResourcesDevice, PoolReusesBestFitAndPreservesState) {
    ResourcePool pool(*api);
    auto old = api->submit();
    auto large = pool.buffer({512, transfers});
    auto small = pool.buffer({128, transfers});
    auto texture = pool.texture({{4,4}, hw::Format::RGBA8, transfers});
    EXPECT_THROW(pool.release(small, old, Access::TransferWrite), std::invalid_argument);
    auto point = api->submit();
    pool.release(large, point, Access::TransferRead);
    pool.release(small, point, Access::TransferWrite);
    pool.release(texture, point, Access::TransferRead);
    point.wait();
    EXPECT_EQ(pool.collect().idleBytes, 704u);
    auto next = pool.buffer({64, Usage::CopySrc});
    EXPECT_EQ(next.handle, small.handle);
    EXPECT_EQ(next.previous, Access::TransferWrite);
    auto nextImage = pool.texture({{4,4}, hw::Format::RGBA8, Usage::CopySrc});
    EXPECT_EQ(nextImage.handle, texture.handle);
    auto current = api->submit();
    EXPECT_THROW(pool.release(small, current, Access::TransferRead), std::invalid_argument);
    EXPECT_EQ(pool.trim(), 512u);
    pool.release(next, current, Access::TransferRead);
    pool.release(nextImage, current, Access::TransferRead);
    current.wait();
    EXPECT_EQ(pool.trim(), 192u);
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(GpuResourcesDevice, CancelledTrimAndCancelledBorrowRestoreIdleResource) {
    ResourcePool pool(*api);
    auto loan = pool.buffer({128, transfers});
    auto point = api->submit();
    pool.release(loan, point, Access::TransferRead);
    point.wait();
    EXPECT_EQ(pool.trim(),128u);
    EXPECT_EQ(pool.collect().idle,0u);
    api->cancel();
    EXPECT_EQ(pool.collect().idle,1u);
    auto next = pool.buffer({64,transfers});
    EXPECT_EQ(next.handle, loan.handle);
    api->cancel();
    EXPECT_EQ(pool.collect().idle,1u);
    pool.close();
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(GpuResourcesDevice, RingWrapsOnlyAfterContiguousRetirement) {
    RingBuffer ring(*api, 64, transfers);
    auto a = ring.allocate(24).value();
    auto b = ring.allocate(32,16).value();
    EXPECT_EQ(b.offset, 32u);
    EXPECT_FALSE(ring.allocate(1));
    ring.cancel(a);
    auto c = ring.allocate(24,16).value();
    EXPECT_EQ(c.offset, 0u);
    ring.cancel(c);
    EXPECT_FALSE(ring.allocate(16));
    auto data = std::make_shared<hw::Bytes>(32, std::byte{17});
    auto out = std::make_shared<hw::Bytes>();
    ring.write(b, data);
    EXPECT_THROW(ring.cancel(b), std::logic_error);
    api->readback({b.buffer,out,b.size,b.offset});
    auto point = api->submit();
    ring.commit(b, point);
    point.wait();
    EXPECT_EQ(*data,*out);
    auto all = ring.allocate(64).value();
    EXPECT_THROW(ring.commit(all, point), std::invalid_argument);
    ring.write(all, std::make_shared<hw::Bytes>(64));
    api->cancel();
    api->cancel();
    ring.cancel(all);
    ring.close();
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
}

StreamingRequest request(uint64_t version, int& calls, std::vector<StreamResult>& results) {
    return {{{Content::Lut, "film"},version}, {{2,2,2}, hw::Format::RGBA8, Usage::CopySrc},
        [&] {
            ++calls;
            std::promise<std::shared_ptr<const hw::Bytes>> pixels;
            pixels.set_value(std::make_shared<hw::Bytes>(32, std::byte{77}));
            return pixels.get_future().share();
        }, [&](StreamResult r) { results.push_back(std::move(r)); }};
}

TEST_F(GpuResourcesDevice, StreamingCoalescesAndPinsUntilReleased) {
    ResourceStreaming streaming(*api);
    int calls = 0;
    std::vector<StreamResult> results;
    auto a = streaming.request(request(1,calls,results));
    streaming.request(request(1,calls,results));
    EXPECT_TRUE(streaming.cancel(a));
    streaming.pump();
    api->submit().wait();
    streaming.pump();
    ASSERT_EQ(results.size(), 2u);
    EXPECT_EQ(results[0].status, StreamStatus::Cancelled);
    ASSERT_EQ(results[1].status, StreamStatus::Ready);
    streaming.request(request(1,calls,results));
    streaming.pump();
    ASSERT_EQ(results.size(), 3u);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(results.back().resident, results[1].resident);
    auto b = api->createBuffer({32, transfers});
    auto data = std::make_shared<hw::Bytes>();
    api->copyToBuffer({b,results.back().resident->texture,hw::Format::RGBA8,{{2,2,2}}});
    api->readback({b,data,32});
    api->destroy(b);
    api->submit().wait();
    EXPECT_EQ(*data, hw::Bytes(32,std::byte{77}));
    EXPECT_EQ(streaming.evictable(), 0u);
    results.clear();
    EXPECT_EQ(streaming.evictable(), 32u);
    ResourcePool pool(*api);
    EXPECT_EQ(streaming.reclaim(pool, {Pressure::Critical,0,32}), 32u);
    streaming.close();
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(GpuResourcesDevice, CancellingPendingProviderDoesNotUploadLateData) {
    ResourceStreaming streaming(*api);
    std::vector<StreamResult> results;
    int calls = 0;
    std::promise<std::shared_ptr<const hw::Bytes>> provider;
    auto pending = request(1,calls,results);
    pending.provide = [&] { ++calls; return provider.get_future().share(); };
    auto ticket = streaming.request(std::move(pending));
    streaming.pump();
    EXPECT_EQ(calls,1);
    EXPECT_TRUE(results.empty());
    EXPECT_TRUE(streaming.cancel(ticket));
    streaming.pump();
    ASSERT_EQ(results.size(),1u);
    EXPECT_EQ(results[0].status,StreamStatus::Cancelled);
    provider.set_value(std::make_shared<hw::Bytes>(32));
    streaming.pump();
    EXPECT_EQ(api->debug().allocated, 0u);
    streaming.close();
}

TEST_F(GpuResourcesDevice, PreviewFirstThenEvictLowerPriorityContent) {
    ResourceStreaming streaming(*api);
    int calls = 0;
    std::vector<StreamResult> results;
    auto background = request(1,calls,results);
    background.key.asset.name = "export";
    background.workload = Workload::Export;
    streaming.request(background);
    streaming.request(request(1,calls,results));
    streaming.pump({},1);
    EXPECT_EQ(calls,1);
    api->submit().wait();
    streaming.pump({},1);
    ASSERT_EQ(results.size(),1u);
    EXPECT_EQ(results.front().resident->key.asset.name,"film");
    auto preview = results.front().resident->texture;
    api->submit().wait();
    streaming.pump();
    ASSERT_EQ(results.size(),2u);
    auto exportTexture = results.back().resident->texture;
    results.clear();
    streaming.pump({Pressure::Elevated,0,32});
    api->submit().wait();
    EXPECT_TRUE(api->valid(preview.id()));
    EXPECT_FALSE(api->valid(exportTexture.id()));
    streaming.close();
}

TEST_F(GpuResourcesDevice, StreamingSkipsStaleWorkAndPausesPrefetch) {
    ResourceStreaming streaming(*api);
    int calls = 0;
    std::vector<StreamResult> results;
    streaming.request(request(1,calls,results));
    streaming.pump();
    auto newer = request(2,calls,results);
    newer.prefetch = true;
    streaming.request(newer);
    api->submit().wait();
    streaming.pump({Pressure::Critical,0,0,true,false});
    EXPECT_EQ(calls,1);
    ASSERT_EQ(results.size(),1u);
    EXPECT_EQ(results.front().status, StreamStatus::Superseded);
    streaming.pump();
    api->submit().wait();
    streaming.pump();
    ASSERT_EQ(results.size(),2u);
    EXPECT_EQ(results.back().status, StreamStatus::Ready);
    results.clear();
    streaming.close();
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
}
} // namespace

} // namespace heisenberg::resource::gpu
