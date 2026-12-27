#pragma once

#include "ExportTypes.hpp"
#include "Configuration/ExportPreflight.hpp"

#include <future>

namespace heisenberg {
// Single use. The value snapshot and all callbacks are owned by this session.
class ExportSession {
  public:
    explicit ExportSession(ExportSessionConfig config, ExportCallbacks callbacks = {});
    ~ExportSession();
    ExportSession(const ExportSession&) = delete;
    ExportSession& operator=(const ExportSession&) = delete;

    PreflightReport preflight() const;
    std::shared_future<ExportStartResult> start();
    std::shared_future<ExportResult> completion() const;
    void wait() const;
    bool cancel();
    bool pause();
    bool resume();
    bool running() const;
    ExportProgress progress() const;
    ExportResult result() const;
    bool onWorker() const;

  private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
} // namespace heisenberg
