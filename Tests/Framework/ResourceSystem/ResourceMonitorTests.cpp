#include <thread>
#include <ResourceSystem/ResourceSystem.hpp>
#include <gtest/gtest.h>
#include <future>
using namespace heisenberg::resource;
using namespace std::chrono_literals;
TEST(ResourceMonitor, GrowthDuringSampleAndHysteresis) {
    ResourceBudget b;
    Domain gpu{Kind::Local, 2};
    b.configure(gpu, 8192, 512);
    auto initial = b.reserve({{gpu, 4096}}).value.commit(gpu, 4096);
    auto boundary = b.boundary(gpu);
    auto growth = b.reserve({{gpu, 256}}).value.commit(gpu, 256);
    auto pending = b.reserve({{gpu, 512}});
    b.sample(gpu, 2, boundary, 8192, 5120);
    b.sample(gpu, 1, 0, 0, 0);
    EXPECT_EQ(b.snapshot()[gpu].headroom(), 1792);
    using enum Pressure;
    uint64_t i = 0;
    for (auto [usage, p] : std::vector<std::pair<int, Pressure>>{
             {69, Normal}, {81, Elevated}, {96, Critical}, {90, Elevated}, {71, Elevated}, {70, Normal}}) {
        b.sample({}, ++i, 0, 100, usage);
        EXPECT_EQ(b.snapshot()[{}].pressure, p);
    }
    b.sample({}, ++i, 0, 0, 0);
    EXPECT_EQ(b.snapshot()[{}].pressure, Critical);
    EXPECT_EQ(b.snapshot()[{}].headroom(), 0);
}
TEST(ResourceMonitor, ListenersCanQueryAndUnsubscribe) {
    ResourceSystem system;
    int events = 0, samples = 0;
    auto subscription = system.subscribe([&](const Event& event) {
        ++events;
        if (event.type == Event::Type::Memory) ++samples;
        EXPECT_EQ(system.snapshot().sequence, event.sequence);
    });
    system.sample();
    EXPECT_EQ(samples, 1);
    const int delivered = events; // A zero DXGI budget also triggers pressure.
    subscription.reset();
    system.sample();
    EXPECT_EQ(events, delivered);
    EXPECT_EQ(system.devices().version, 0);
}

TEST(ResourceMonitor, PressureDisablesPrefetchAndStopInterruptsLongInterval) {
    ResourceConfig config;
    config.cpuLimit = 100;
    config.interval = 60s;
    ResourceSystem system(config);
    auto pressure = system.reserve({{Domain{}, 96}});
    ASSERT_TRUE(pressure);
    std::promise<void> sampled;
    std::atomic<bool> signalled{};
    auto subscription = system.subscribe([&](const Event& e) {
        if (e.type == Event::Type::Memory && !signalled.exchange(true)) sampled.set_value();
    });
    std::jthread worker([&](std::stop_token stop) { system.monitor(stop); });
    ASSERT_EQ(sampled.get_future().wait_for(3s), std::future_status::ready);
    worker.request_stop();
    worker.join();
    EXPECT_FALSE(system.allowPrefetch());
    pressure.value.cancel();
    system.sample();
    EXPECT_TRUE(system.allowPrefetch());
}
