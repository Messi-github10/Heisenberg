#pragma once

#include "FrameBuilder.hpp"

#include <RenderEngine/MultithreadedRendering/FrameScheduler/FrameScheduler.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace heisenberg::MultithreadedRendering {

struct FrameConfig {
    size_t capacity = 16;
    size_t maxInFlight = 3;
    FramePolicy policy;
    hw::DriverConfig driver;
};

// FIFO control commands are independent of frame backpressure.
// Stop rejects new commands and drains accepted control work before joining.
class RenderThread {
  public:
    using Task = std::function<void()>;
    // Returns milliseconds until the next clock tick; negative stops playback.
    using ClockTask = std::function<int()>;

    RenderThread();
    RenderThread(ThreadManager& manager, uint64_t instance);
    ~RenderThread();
    RenderThread(const RenderThread&) = delete;
    RenderThread& operator=(const RenderThread&) = delete;

    void start(ClockTask clock = {});
    void startFrames(Planner, FrameConfig config = {}, ClockTask clock = {});
    Admission submit(FrameRequest);
    void advance(uint64_t generation, MediaTime now);
    bool cancel(uint64_t requestId);
    // Render-thread only. Finish control recordings before returning to the loop.
    hw::DriverApi& driver();
    FrameStatisticsSummary statistics();
    void stop();
    // Throws std::runtime_error when no worker is accepting commands.
    void post(Task task);
    // Propagates task exceptions. A call from the worker executes inline.
    void postSync(Task task);
    void setPlaying(bool playing);
    bool isCurrentThread() const;
    bool isRunning() const;
    // Asynchronous command/clock failures do not kill the worker. The owner can
    // retrieve them here; synchronous failures are delivered to their caller.
    std::exception_ptr takeException();

  private:
    void run();
    void recordException(std::exception_ptr exception);

    struct Frames;
    void startImpl(ClockTask, Planner, FrameConfig);
    ThreadEntry entry();
    void requestStop();
    void join();
    void scheduleLocked();
    void pump();
    void notify(Task);
    void deliver(Delivery);
    void publishReady();
    void build(RenderFrameContext&, std::shared_ptr<pr::RenderTaskContext>, pr::Stage);
    void built(std::shared_ptr<pr::RenderTaskContext>, pr::Stage, JobResult);
    FrameStatus currentStatus(const RenderFrameContext&);
    std::unique_ptr<ThreadManager> owned_;
    ThreadManager* manager_ = nullptr;
    uint64_t instance_ = 0;
    bool registered_ = false;
    std::unique_ptr<Frames> frames_;
    // Serializes external start/join, never held by a worker-side stop.
    std::mutex lifecycleMutex_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> pending_;
    std::deque<std::exception_ptr> exceptions_;
    ClockTask clock_;
    std::thread::id workerId_;
    bool running_ = false;
    bool playing_ = false;
    // Every explicit clock-state request invalidates an in-flight clock result
    // and its deadline, even setPlaying(true) while already playing.
    uint64_t clockEpoch_ = 0;
};

} // namespace heisenberg::MultithreadedRendering
