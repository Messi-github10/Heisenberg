#include <thread>
#include <ResourceSystem/ResourceSystem.hpp>
#include <gtest/gtest.h>
#include <future>
using namespace heisenberg::resource;
using namespace std::chrono_literals;
TEST(CpuBufferPool, AlignmentPaddingAndLateReaders) {
    ResourceBudget b;
    CpuBufferPool pool(b, 1024);
    EXPECT_FALSE(pool.borrow({1, 3}));
    EXPECT_FALSE(pool.borrow({SIZE_MAX}));
    auto first = pool.borrow({97, 128, 31, true});
    ASSERT_TRUE(first);
    auto id = first.value.id;
    auto bytes = first.value.writable();
    EXPECT_EQ(reinterpret_cast<uintptr_t>(bytes.data()) % 128, 0);
    EXPECT_EQ(bytes.data()[127], std::byte{});
    auto slice = first.value.slice(3, 20);
    EXPECT_TRUE(first.value.writable().empty());
    first.value = {};
    EXPECT_EQ(pool.idleBytes(), 0);
    std::async(std::launch::async, [s = std::move(slice)]() mutable { s.reset(); }).get();
    EXPECT_EQ(pool.idleBytes(), 128);
    auto second = pool.borrow({100});
    EXPECT_EQ(second.value.id, id);
    pool.close();
    EXPECT_FALSE(pool.borrow({1}));
    EXPECT_EQ(b.snapshot()[{}].tracked, 128);
    second.value = {};
    EXPECT_EQ(b.snapshot()[{}].tracked, 0);
}
TEST(CpuBufferPool, ReturningCachedBlockWakesBlockedAllocation) {
    ResourceBudget budget;
    budget.configure({}, 256);
    CpuBufferPool pool(budget, 256);
    auto first = pool.borrow({200});
    ASSERT_TRUE(first);
    auto waiter = std::async(std::launch::async, [&] {
        return pool.borrow({100, 64, 0, false, true}, {"export", Clock::now() + 1s});
    });
    EXPECT_EQ(waiter.wait_for(5ms), std::future_status::timeout);
    first.value = {};
    EXPECT_TRUE(waiter.get());
    EXPECT_EQ(budget.snapshot()[{}].tracked, 0);
}

TEST(CpuBufferPool, BucketsDirectAndTrim) {
    ResourceBudget budget;
    budget.configure({}, 512);
    CpuBufferPool pool(budget, 512);
    auto warm = pool.borrow({128});
    ASSERT_TRUE(warm);
    EXPECT_EQ(warm.value.capacity, 128);
    auto id = warm.value.id;
    warm.value = {};
    for (int i = 0; i < 10000; ++i) {
        auto hit = pool.borrow({127});
        ASSERT_TRUE(hit);
        ASSERT_EQ(hit.value.id, id);
        ASSERT_FALSE(hit.value.slice(120, 8));
    }
    auto larger = pool.borrow({129});
    ASSERT_TRUE(larger);
    EXPECT_EQ(larger.value.capacity, 256);
    EXPECT_EQ(pool.trim(), 128);
    auto direct = pool.borrow({129, 64, 3, false, true});
    ASSERT_TRUE(direct);
    EXPECT_EQ(direct.value.capacity, 132);
    direct.value = {};
    EXPECT_EQ(pool.idleBytes(), 0);
    EXPECT_EQ(pool.borrow({257}).error, Error::WouldBlock);
    larger.value = {};
    EXPECT_EQ(pool.trim(), 256);
    EXPECT_EQ(budget.snapshot()[{}].tracked, 0);
}

TEST(CpuBufferPool, CloseWakesBorrowerWithoutClosingSharedLedger) {
    ResourceBudget budget;
    budget.configure({}, 128);
    CpuBufferPool pool(budget, 128);
    auto live = pool.borrow({128});
    ASSERT_TRUE(live);
    auto waiter =
        std::async(std::launch::async, [&] { return pool.borrow({128}, {"waiting", Clock::now() + 3s}); });
    EXPECT_EQ(waiter.wait_for(5ms), std::future_status::timeout);
    pool.close();
    EXPECT_EQ(waiter.wait_for(1s), std::future_status::ready);
    EXPECT_EQ(waiter.get().error, Error::Closed);
    live.value = {};
    EXPECT_TRUE(budget.reserve({{Domain{}, 128}}));
}
