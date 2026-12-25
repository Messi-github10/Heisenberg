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
TEST(DeviceRecovery, OldFailuresCannotInvalidateReplacement) {
    DeviceManager m([](auto&, auto) { return std::make_shared<int>(); });
    m.publish({gpu(1), gpu(2)});
    auto other = m.acquire(2, Api::Vulkan);
    for (int i = 0; i < 100; ++i) {
        auto a = m.acquire(1, Api::D3D11);
        ASSERT_TRUE(a);
        auto k = a.value.key();
        EXPECT_TRUE(m.invalidate(k));
        auto b = m.acquire(1, Api::D3D11);
        EXPECT_GT(b.value.key().generation, k.generation);
        EXPECT_FALSE(m.invalidate(k));
        EXPECT_FALSE(a.value);
        EXPECT_TRUE(b.value);
        EXPECT_TRUE(other.value);
    }
}

TEST(DeviceRecovery, FailedRebuildAndShutdownDuringRetry) {
    std::latch entered(1), release(1);
    std::atomic<int> attempts{};
    DeviceManager devices([&](auto&, auto) {
        if (++attempts == 2) throw std::runtime_error("injected failure");
        if (attempts == 3) {
            entered.count_down();
            release.wait();
        }
        return std::make_shared<int>(42);
    });
    devices.publish({gpu(1)});
    auto old = devices.acquire(1, Api::D3D11);
    ASSERT_TRUE(old);
    auto pin = old.value.context<int>();
    ASSERT_TRUE(devices.invalidate(old.value.key()));
    auto failed = devices.acquire(1, Api::D3D11);
    EXPECT_EQ(failed.error, Error::CreationFailed);
    EXPECT_EQ(failed.detail, "injected failure");
    auto rebuild = std::async(std::launch::async, [&] { return devices.acquire(1, Api::D3D11); });
    entered.wait();
    auto report = devices.shutdown({});
    release.count_down();
    EXPECT_EQ(rebuild.get().error, Error::DeviceLost);
    EXPECT_EQ(devices.acquire(1, Api::D3D11).error, Error::Closed);
    EXPECT_EQ(report.at(old.value.key()), 2u);
    EXPECT_FALSE(old.value.context<int>());
    EXPECT_EQ(*pin, 42);
    pin.reset();
    old.value = {};
    EXPECT_TRUE(devices.shutdown({}).empty());
}
