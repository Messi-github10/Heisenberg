#include <thread>
#include <ResourceSystem/ResourceSystem.hpp>
#include <gtest/gtest.h>
#include <future>
using namespace heisenberg::resource;
using namespace std::chrono_literals;
TEST(ResourceBudget, AtomicAdmissionRollbackAndSharedCharge) {
    ResourceBudget b;
    Domain gpu{Kind::Local, 1};
    b.configure({}, 10);
    b.configure(gpu, 8);
    auto a = b.reserve({{gpu, 8}, {{}, 6}});
    ASSERT_TRUE(a);
    EXPECT_EQ(b.reserve({{gpu, 1}, {{}, 4}}).error, Error::WouldBlock);
    EXPECT_EQ(b.snapshot()[{}].pending, 6);
    auto charge = a.value.commit(gpu, 5);
    auto copy = charge;
    a.value.cancel();
    EXPECT_FALSE(a.value.commit(gpu, 3));
    charge.reset();
    EXPECT_EQ(b.snapshot()[gpu].tracked, 5);
    EXPECT_EQ(b.snapshot()[gpu].pending, 0);
    copy.reset();
    EXPECT_EQ(b.snapshot()[gpu].tracked, 0);
    EXPECT_EQ(b.reserve({{gpu, 9}}).error, Error::RequestTooLarge);
}
TEST(ResourceBudget, CancellationCloseAndDeadline) {
    ResourceBudget b;
    b.configure({}, 1);
    auto a = b.reserve({{{}, 1}});
    auto wait = [&](std::stop_token token) {
        return b.reserve({{{}, 1}}, {"export", Clock::now() + 2s, token}).error;
    };
    EXPECT_EQ(b.reserve({{{}, 1}}, {"test", Clock::now() + 1ms}).error, Error::Timeout);
    std::stop_source cancel;
    auto job = std::async(std::launch::async, wait, cancel.get_token());
    cancel.request_stop();
    EXPECT_EQ(job.get(), Error::Cancelled);
    auto job2 = std::async(std::launch::async, wait, std::stop_token{});
    b.close();
    EXPECT_EQ(job2.get(), Error::Closed);
    a.value.cancel();
    EXPECT_EQ(b.snapshot()[{}].pending, 0);
}

TEST(ResourceBudget, WaitingExportSurvivesBudgetDropAndRepeatedPreviewRequests) {
    Domain local{Kind::Local, 3};
    ResourceBudget b;
    b.configure(local, 100);
    b.sample(local, 1, 0, 100, 0);
    auto live = b.reserve({{local, 80}}).value.commit(local, 80);
    auto job = std::async(std::launch::async,
                          [&] { return b.reserve({{local, 50}}, {"export", Clock::now() + 3s}); });
    auto until = Clock::now() + 1s;
    while (Clock::now() < until && b.reserve({{local, 1}}))
        std::this_thread::yield();
    for (int i = 0; i < 100; ++i)
        ASSERT_EQ(b.reserve({{local, 1}}, {"preview"}).error, Error::WouldBlock);
    b.sample(local, 2, b.boundary(local), 25, 0);
    live.reset();
    EXPECT_EQ(job.wait_for(5ms), std::future_status::timeout);
    b.sample(local, 3, b.boundary(local), 100, 0);
    auto grant = job.get();
    ASSERT_TRUE(grant);
    auto frame = grant.value.commit(local, 40);
    grant.value.cancel();
    grant.value.cancel();
    EXPECT_EQ(b.snapshot()[local].headroom(), 60);
    frame.reset();
    // An old driver sample cannot confirm that the released memory is reusable.
    EXPECT_EQ(b.snapshot()[local].tracked, 0);
    EXPECT_EQ(b.snapshot()[local].pending, 0);
    EXPECT_EQ(b.snapshot()[local].headroom(), 60);
    b.sample(local, 4, b.boundary(local), 100, 0);
    EXPECT_EQ(b.snapshot()[local].headroom(), 100);
}
