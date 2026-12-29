#pragma once

#include <Project/VideoProject.hpp>

#include "ExportSession.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace heisenberg {

struct ExportRequest {
    ProjectSnapshot snapshot;
    std::string outputPath;
    // The project chooses H.264 for SDR or HEVC Main10 for PQ/HLG.
    // A codec supplied here is a constraint. Use configuration for a
    // different delivery standard, including SDR from an HDR project.
    std::optional<ExportVideoCodec> videoCodec;
    int crf = 20;
    std::string preset = "medium";
    bool overwrite = false;
    bool hardwareDecode = false;
    std::optional<effects::EffectGraph> effectGraph;
    bool allowDecodeFallback = true;
    // When supplied this replaces all legacy output fields.
    std::optional<ExportConfiguration> configuration;
};

ExportSessionConfig freezeExport(ExportRequest request);

class ExportEngine {
  public:
    ExportEngine();
    ~ExportEngine();
    ExportEngine(const ExportEngine&) = delete;
    ExportEngine& operator=(const ExportEngine&) = delete;

    bool start(ExportRequest request, std::string* error = nullptr);
    static PreflightReport preflight(ExportRequest request);
    bool pause();
    bool resume();
    void cancel();
    void wait();
    void shutdown();
    bool running() const;
    ExportProgress progress() const;
    ExportResult result() const;

    std::function<void(const ExportProgress&)> onProgress;
    std::function<void(const ExportResult&)> onFinished;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg
