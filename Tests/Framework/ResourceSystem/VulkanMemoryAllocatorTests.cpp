#include <ResourceSystem/ResourceSystem.hpp>
#include <ResourceSystem/Runtime/Vulkan/MemoryAllocator/MemoryAllocator.hpp>
#include <ResourceSystem/Runtime/Vulkan/VulkanContext.hpp>
#include <ResourceSystem/Runtime/D3D11/D3D11Context.hpp>
#include <gtest/gtest.h>
using namespace heisenberg::resource;
using namespace heisenberg::renderer;
TEST(DeviceInterop, DecodeFirstAndIndependentAdapters) {
    auto& system = applicationResources();
    auto devices = system.start();
    unsigned count = 0;
    std::vector<DeviceLease> active;
    for (const auto& d : devices.items) {
        if (d.software || !d.d3d) continue;
        std::cout << d.name << " LUID=" << d.id << " Vulkan match=" << d.matched << '\n';
        auto a = system.acquire(d.id, Api::D3D11);
        ASSERT_TRUE(a) << a.detail;
        auto native = a.value.context<D3D11Context>();
        ASSERT_TRUE(native);
        EXPECT_EQ(native->identity().adapter, d.id);
        auto b = system.acquire(d.id, Api::D3D11);
        EXPECT_EQ(native, b.value.context<D3D11Context>());
        active.push_back(std::move(a.value));
        ++count;
    }
    if (count < 2) GTEST_SKIP() << "Only " << count << " hardware DXGI adapters";
}
TEST(VulkanMemoryAllocator, SharedBlocksAndReadback) {
    auto& system = applicationResources();
    auto list = system.start();
    if (std::ranges::none_of(list.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    auto a = system.videoDevice(Api::Vulkan);
    ASSERT_TRUE(a) << a.detail;
    auto b = system.videoDevice(Api::Vulkan);
    ASSERT_TRUE(b);
    auto& allocator = a.value.context<VulkanContext>()->allocator();
    EXPECT_EQ(&allocator, &b.value.context<VulkanContext>()->allocator());
    auto stats = allocator.statsReader();
    auto total = [&] {
        uint64_t sum = 0;
        for (auto& h : stats(false).heaps)
            sum += h.blockBytes;
        return sum;
    };
    auto tracked = [&] {
        auto ledger = system.snapshot().accounts;
        auto id = a.value.key().id;
        return ledger[{Kind::Local, id}].tracked + ledger[{Kind::NonLocal, id}].tracked;
    };
    const auto initial = tracked();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = 4096;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer handle{};
    auto block = allocator.buffer(info, handle, true, false, 64, true);
    EXPECT_GT(tracked(), initial);
    EXPECT_EQ(total(), tracked());
    uint32_t value = 42, copy = 0;
    allocator.write(block, &value, sizeof(value));
    a.value = {};
    allocator.read(block, &copy, sizeof(copy));
    EXPECT_EQ(copy, value);
    EXPECT_THROW(allocator.write(block, &value, 4097), std::invalid_argument);
    block.reset();
    uint64_t released = 0;
    for (auto& [domain, account] : system.snapshot().accounts)
        if (domain.adapter == b.value.key().id) released += account.tracked;
    EXPECT_EQ(released, initial);
}

TEST(VulkanMemoryAllocator, QuarantinesOldGenerationUntilBlocksReturn) {
    auto& system = applicationResources();
    auto list = system.start();
    if (std::ranges::none_of(list.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    auto a = system.videoDevice(Api::Vulkan);
    ASSERT_TRUE(a) << a.detail;
    auto key = a.value.key();
    auto ctx = a.value.context<VulkanContext>();
    auto stats = ctx->allocator().statsReader();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = 256;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer{};
    auto block = ctx->allocator().buffer(info, buffer, true, false, 64, true);
    EXPECT_EQ(system.snapshot().vulkan, key);
    EXPECT_TRUE(system.reportFailure(key, VK_ERROR_DEVICE_LOST, "injected"));
    EXPECT_FALSE(system.reportFailure(key, VK_ERROR_DEVICE_LOST, "duplicate"));
    EXPECT_FALSE(a.value);
    EXPECT_THROW(stats(false), std::logic_error);
    EXPECT_EQ(system.acquire(key.id, key.api).error, Error::DeviceLost);
    ctx.reset();
    a.value = {};
    EXPECT_EQ(system.acquire(key.id, key.api).error, Error::DeviceLost);
    block.reset();
    auto b = system.acquire(key.id, key.api);
    ASSERT_TRUE(b) << b.detail;
    EXPECT_GT(b.value.key().generation, key.generation);
    EXPECT_FALSE(system.reportFailure(key, VK_ERROR_DEVICE_LOST, "late"));
    EXPECT_TRUE(b.value);
}

TEST(VulkanMemoryAllocator, RefusesBlockGrowthAndRollsBackDeniedAllocation) {
    auto& system = applicationResources();
    auto list = system.start();
    if (std::ranges::none_of(list.items, [](auto& d) { return d.vulkan && !d.software; }))
        GTEST_SKIP() << "No hardware Vulkan adapter";
    auto gpu = system.videoDevice(Api::Vulkan);
    ASSERT_TRUE(gpu) << gpu.detail;
    auto& allocator = gpu.value.context<VulkanContext>()->allocator();
    const Domain local{Kind::Local, gpu.value.key().id};
    const Domain host{Kind::NonLocal, gpu.value.key().id};
    auto before = system.snapshot().accounts;
    auto pressure = system.reserve({{local, before.at(local).headroom()}, {host, before.at(host).headroom()}});
    ASSERT_TRUE(pressure);
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = 4096;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer handle{};
    EXPECT_THROW(allocator.buffer(info, handle, true, false, 64, true), std::runtime_error);
    EXPECT_EQ(handle, VK_NULL_HANDLE);
    pressure.value.cancel();
    auto after = system.snapshot().accounts;
    for (auto domain : {local, host}) {
        EXPECT_EQ(before.at(domain).tracked, after.at(domain).tracked);
        EXPECT_EQ(before.at(domain).pending, after.at(domain).pending);
    }
    EXPECT_TRUE(allocator.buffer(info, handle, true, false, 64, true));
}
