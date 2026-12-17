#include <gtest/gtest.h>
#include <ThreadSystem/ThreadManager/ThreadManager.hpp>
#include <ThreadSystem/JobSystem/JobSystem.hpp>
#include <latch>
#include <semaphore>

namespace heisenberg {
namespace {

TEST(ThreadSystem, WorkerBudget) {
    EXPECT_EQ(ThreadConfig{0}.workerCount(), 1u);
    EXPECT_EQ(ThreadConfig{1}.workerCount(), 1u);
    EXPECT_EQ(ThreadConfig{13}.workerCount(), 6u);
    EXPECT_EQ(ThreadConfig{128}.workerCount(), 16u);
    ThreadConfig config{12};
    config.workerOverride = 3;
    EXPECT_EQ(config.workerCount(), 3u);
    config.workerOverride = 0;
    EXPECT_THROW(config.workerCount(), std::invalid_argument);
    EXPECT_THROW(JobSystem(JobSystemConfig{0}), std::invalid_argument);
}

TEST(ThreadSystem, IdentityWakeAndCleanup) {
    std::binary_semaphore signal(0);
    std::latch ready(1);
    std::thread::id owner, cleanup;
    DedicatedThread thread({
        [&](std::stop_token stop) {
            owner = std::this_thread::get_id();
            EXPECT_TRUE(thread.isCurrentThread());
            ready.count_down();
            signal.acquire();
            EXPECT_TRUE(stop.stop_requested());
        },
        [&] { signal.release(); },
        [&] { cleanup = std::this_thread::get_id(); }
    });
    thread.start();
    ready.wait();
    EXPECT_FALSE(thread.isCurrentThread());
    EXPECT_EQ(thread.status().id, owner);
    thread.requestStop();
    thread.requestStop();
    thread.join();
    EXPECT_EQ(owner, cleanup);
    EXPECT_EQ(thread.status().state, ThreadState::Exited);
    EXPECT_THROW(thread.start(), std::logic_error);
}

TEST(ThreadSystem, RegistryReportsExceptionsAndAllowsReuseAfterJoin) {
    ThreadManager manager;
    ThreadKey key{ThreadRole::Decode, 1};
    EXPECT_THROW(manager.jobs(), std::logic_error);
    manager.start(ThreadConfig{4});
    EXPECT_EQ(manager.jobs().workerCount(), 2u);
    bool cleaned = false;
    manager.startThread(key, "decode", {
        [](auto) { throw std::runtime_error("decode"); }, {}, [&] { cleaned = true; }
    });
    EXPECT_THROW(manager.startThread(key, "duplicate", {[](auto) {}}), std::logic_error);
    manager.startThread({ThreadRole::Decode, 2}, "decode2", {[](auto) {}});
    auto snapshot = manager.snapshot();
    ASSERT_EQ(snapshot.size(), 2u);
    EXPECT_EQ(snapshot[0].name, "decode");
    auto status = manager.stopThread(key);
    EXPECT_TRUE(cleaned);
    EXPECT_EQ(status.state, ThreadState::Failed);
    ASSERT_TRUE(status.error);
    EXPECT_THROW(std::rethrow_exception(status.error), std::runtime_error);
    manager.startThread(key, "again", {[](auto) {}});
    manager.shutdown();
    EXPECT_TRUE(manager.snapshot().empty());
}

TEST(ThreadSystem, SingleWorkerGraphRetainsDataAndPostsOnce) {
    JobSystem jobs({1});
    JobSubmission job;
    auto input = std::make_shared<const int>(21);
    auto output = std::make_shared<int>();
    job.input = input;
    job.output = output;
    auto first = job.graph.emplace([in = input.get(), out = output.get()] { *out = *in; });
    first.precede(job.graph.emplace([out = output.get()] { *out *= 2; }));
    input.reset();
    output.reset();
    std::function<void()> pending;
    int calls = 0;
    job.post = [&](auto fn) { pending = std::move(fn); };
    job.onComplete = [&, owner = std::this_thread::get_id()](JobResult result) {
        EXPECT_EQ(owner, std::this_thread::get_id());
        EXPECT_EQ(*std::static_pointer_cast<int>(result.output), 42);
        ++calls;
    };
    auto handle = jobs.submit(std::move(job));
    jobs.drain();
    EXPECT_EQ(handle.get().status, JobStatus::Succeeded);
    EXPECT_FALSE(handle.cancel());
    EXPECT_EQ(calls, 0);
    ASSERT_TRUE(pending);
    pending();
    EXPECT_EQ(calls, 1);
}

TEST(ThreadSystem, QueueCapacityCancellationAndIndependentCategories) {
    JobSystem jobs({2, 1, 1});
    std::latch entered(1), release(1);
    JobSubmission blocker;
    blocker.graph.emplace([&] { entered.count_down(); release.wait(); });
    auto running = jobs.submit(std::move(blocker));
    entered.wait();
    JobSubmission stale;
    stale.graph.emplace([] { ADD_FAILURE() << "queued job executed"; });
    auto queued = jobs.submit(std::move(stale));
    EXPECT_EQ(queued.status(), JobStatus::Queued);
    EXPECT_EQ(jobs.submit({}).status(), JobStatus::Rejected);
    JobSubmission other;
    other.category = JobCategory::Export;
    EXPECT_EQ(jobs.submit(std::move(other)).get().status, JobStatus::Succeeded);
    EXPECT_TRUE(queued.cancel());
    EXPECT_FALSE(queued.cancel());
    EXPECT_EQ(queued.get().status, JobStatus::Cancelled);
    auto next = jobs.submit({});
    EXPECT_EQ(next.status(), JobStatus::Queued);
    jobs.stopAccepting();
    EXPECT_EQ(jobs.submit({}).status(), JobStatus::Rejected);
    release.count_down();
    jobs.drain();
    EXPECT_EQ(next.get().status, JobStatus::Succeeded);
    EXPECT_EQ(running.get().status, JobStatus::Succeeded);
}

TEST(ThreadSystem, CooperativeStopAndGraphFailure) {
    JobSystem jobs({1});
    JobSubmission job;
    std::latch entered(1), stopped(1);
    job.graph.emplace([&, token = job.stopToken()] {
        std::stop_callback callback(token, [&] { stopped.count_down(); });
        entered.count_down();
        stopped.wait();
    });
    auto handle = jobs.submit(std::move(job));
    entered.wait();
    EXPECT_TRUE(handle.cancel());
    EXPECT_EQ(handle.get().status, JobStatus::Cancelled);

    JobSubmission failure;
    failure.graph.emplace([] { throw std::runtime_error("task"); });
    auto result = jobs.submit(std::move(failure)).get();
    EXPECT_EQ(result.status, JobStatus::Failed);
    ASSERT_TRUE(result.error);
    EXPECT_THROW(std::rethrow_exception(result.error), std::runtime_error);
}

TEST(ThreadSystem, ConcurrentCancelAndCompletionPublishExactlyOnce) {
    JobSystem jobs({4, 512, 4});
    std::atomic<int> posted = 0;
    std::vector<JobHandle> handles;
    for (int i = 0; i < 500; ++i) {
        JobSubmission job;
        job.graph.emplace([] {});
        job.post = [&](auto) { ++posted; };
        job.onComplete = [](auto) {};
        handles.push_back(jobs.submit(std::move(job)));
    }
    auto cancel = [&] { for (auto& handle : handles) handle.cancel(); };
    std::jthread peer(cancel);
    cancel();
    peer.join();
    jobs.drain();
    EXPECT_EQ(posted, 500);
    for (const auto& handle : handles) {
        const auto status = handle.get().status;
        EXPECT_TRUE(status == JobStatus::Succeeded || status == JobStatus::Cancelled);
    }
}

TEST(ThreadSystem, ShutdownCancelsObsoleteWorkOnBehalfOfOwnerAndReportsCleanupFailure) {
    std::binary_semaphore posted(0);
    std::function<void()> message;
    std::thread::id received;
    ThreadManager manager;
    manager.start(ThreadConfig{2});
    auto& owner = manager.startThread({ThreadRole::Render, 7}, "render", {
        [&](auto) {
            posted.acquire();
            message();
        }, {}, [] { throw std::runtime_error("cleanup"); }
    });
    const auto ownerId = owner.status().id;
    JobSubmission job;
    std::latch entered(1);
    job.graph.emplace([&, token = job.stopToken()] {
        std::latch stopped(1);
        std::stop_callback cb(token, [&] { stopped.count_down(); });
        entered.count_down();
        stopped.wait();
    });
    job.post = [&](auto fn) {
        message = std::move(fn);
        posted.release();
    };
    job.onComplete = [&](JobResult result) {
        received = std::this_thread::get_id();
        EXPECT_EQ(result.status, JobStatus::Cancelled);
    };
    auto obsolete = manager.jobs().submit(std::move(job));
    entered.wait();
    auto failures = manager.shutdown([&] { EXPECT_TRUE(obsolete.cancel()); });
    EXPECT_EQ(received, ownerId);
    ASSERT_EQ(failures.size(), 1u);
    EXPECT_EQ(failures.front().name, "render");
    EXPECT_EQ(failures.front().status.state, ThreadState::Failed);
}

TEST(ThreadSystem, ShutdownDrainsBeforeProducersThenDrivers) {
    std::atomic<int> phase = 0;
    ThreadManager manager;
    manager.start(ThreadConfig{2});
    auto wait = [](std::stop_token token) {
        std::latch stopped(1);
        std::stop_callback cb(token, [&] { stopped.count_down(); });
        stopped.wait();
    };
    manager.startThread({ThreadRole::Driver, 1}, "driver", {
        wait, {}, [&] { EXPECT_EQ(phase.exchange(3), 2); }
    });
    manager.startThread({ThreadRole::Render, 1}, "render", {
        wait, {}, [&] { EXPECT_EQ(phase.exchange(2), 1); }
    });
    JobSubmission job;
    job.post = [&](auto) { EXPECT_EQ(phase.exchange(1), 0); };
    job.onComplete = [](auto) {};
    auto handle = manager.jobs().submit(std::move(job));
    manager.shutdown([&] {
        EXPECT_EQ(manager.jobs().submit({}).status(), JobStatus::Rejected);
    });
    EXPECT_EQ(phase, 3);
    EXPECT_EQ(handle.status(), JobStatus::Succeeded);
    EXPECT_FALSE(handle.cancel());
    manager.shutdown();
}

} // namespace
} // namespace heisenberg
