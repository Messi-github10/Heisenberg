#pragma once

#include <cstddef>
#include <cstdint>
#include <future>
#include <functional>
#include <memory>
#include <string>

namespace heisenberg {

// Controls admission of export sessions. The default deliberately preserves the
// historical two-session limit while making the application policy explicit.
enum class ExportAdmissionPolicy { Queue, RejectWhenBusy };

struct ExportSchedulerConfig {
    size_t maxActiveSessions = 2;
    size_t maxQueuedSessions = 64;
    ExportAdmissionPolicy admission = ExportAdmissionPolicy::Queue;
};

struct ExportSchedulerReport {
    ExportSchedulerConfig configuration;
    size_t activeSessions = 0;
    size_t queuedSessions = 0;
    bool shuttingDown = false;
};

// The scheduler owns ThreadManager lifecycle on its owner thread. ExportWork
// callbacks must be safe to call from that thread and from a worker thread.
struct ExportWork {
    uint64_t id = 0;
    std::function<void()> execute;
    std::function<void()> wake;
    std::function<bool()> stopped;
    // Empty error is reserved for cancellation. A non-empty error is rejection
    // or startup failure and is deliberately kept distinct by the session.
    std::function<void(std::string)> fail;
    std::promise<void> joined;
};

class ExportScheduler {
  public:
    explicit ExportScheduler(ExportSchedulerConfig = {});
    ~ExportScheduler();
    ExportScheduler(const ExportScheduler&) = delete;
    ExportScheduler& operator=(const ExportScheduler&) = delete;

    std::shared_future<void> schedule(ExportWork);
    void wake();
    void configure(ExportSchedulerConfig);
    ExportSchedulerReport report() const;
    void shutdown();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Application-level facade retained for existing ExportSession callers.
// Configuration should normally be supplied during application startup before
// the first session is started. Reconfiguration is accepted while idle.
void configureExportScheduler(ExportSchedulerConfig);
ExportSchedulerConfig exportSchedulerConfiguration();
ExportSchedulerReport exportSchedulerReport();
std::shared_future<void> scheduleExport(ExportWork);
void wakeExportScheduler();

} // namespace heisenberg
