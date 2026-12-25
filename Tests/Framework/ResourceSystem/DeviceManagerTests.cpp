#include <ResourceSystem/Device/DeviceManager.hpp>
#include <gtest/gtest.h>
#include <future>
#include <latch>
using namespace heisenberg::resource;
using namespace std::chrono_literals;
namespace {
DeviceInfo gpu(DeviceId id) {
    DeviceInfo d{id, "same model", 5, 7};
    d.d3d = d.vulkan = d.matched = true;
    return d;
}
} // namespace
TEST(DeviceManager, ConcurrentAcquireCancellationAndRemoval) {
    std::latch started(1), release(1);
    std::atomic<int> calls{};
    DeviceManager m([&](auto&, auto) {
        ++calls;
        started.count_down();
        release.wait();
        return std::make_shared<int>(42);
    });
    m.publish({gpu(1)});
    auto open = [&] { return m.acquire(1, Api::D3D11, {"client", Clock::now() + 2s}); };
    auto pending = std::async(std::launch::async, open);
    started.wait();
    std::stop_source source;
    auto waiter = std::async(std::launch::async, [&] {
        return m.acquire(1, Api::D3D11, {"wait", Clock::now() + 2s, source.get_token()});
    });
    source.request_stop();
    EXPECT_EQ(waiter.get().error, Error::Cancelled);
    auto second = std::async(std::launch::async, open);
    release.count_down();
    auto a = pending.get(), b = second.get();
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a.value.key(), b.value.key());
    EXPECT_EQ(calls, 1);
    m.publish({gpu(2), gpu(1)});
    EXPECT_TRUE(a.value);
    m.publish({gpu(2)});
    EXPECT_FALSE(a.value);
    EXPECT_EQ(open().error, Error::DeviceMissing);
    EXPECT_EQ(m.shutdown({}).at(a.value.key()), 2);
}
TEST(DeviceManager, UnplugDuringCreation) {
    std::latch ready(1), finish(1);
    DeviceManager m([&](auto&, auto) {
        ready.count_down();
        finish.wait();
        return std::make_shared<int>();
    });
    m.publish({gpu(1)});
    auto result = std::async(std::launch::async, [&] { return m.acquire(1, Api::D3D11); });
    ready.wait();
    m.publish({});
    finish.count_down();
    EXPECT_EQ(result.get().error, Error::DeviceLost);
    EXPECT_TRUE(m.shutdown({}).empty());
}
