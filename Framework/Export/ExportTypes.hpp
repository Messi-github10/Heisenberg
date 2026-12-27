#pragma once

#include <Export/Configuration/ResolvedExportConfiguration.hpp>
#include <Media/Encoder/Encoding.hpp>

#include <functional>

namespace heisenberg {
enum class ExportState {
    Idle,
    Created = Idle,
    Preparing,
    Running,
    Rendering = Running,
    Paused,
    Draining,
    Finalizing,
    Committing,
    Cancelling,
    Succeeded,
    Cancelled,
    Failed
};
enum class ExportStartStatus { Ready, Failed, Cancelled };

struct ExportStartResult {
    ExportStartStatus status;
    std::string error;
    ResolvedExportConfiguration resolved;
};

struct ExportStreamProgress {
    std::string id;
    int64_t accepted = 0, total = 0;
    uint64_t packets = 0, written = 0, bytes = 0;
    std::optional<int64_t> lastDts;
    int index = -1;
    Rational packetTimeBase, containerTimeBase;
};

struct ExportTargetProgress {
    std::string path;
    ExportStreamProgress video;
    std::vector<ExportStreamProgress> audio;
    double fraction = 0;
};

struct ExportProgress {
    ExportState state = ExportState::Idle;
    int64_t completedFrames = 0, totalFrames = 0;
    int64_t completedSamples = 0, totalSamples = 0;
    double fraction = 0.0;
    std::optional<double> etaSeconds;
    int pass = 1, passes = 1;
    uint64_t sessionId = 0, sequence = 0;
    std::vector<ExportTargetProgress> targets;
    size_t peakFrames = 0;
    uint64_t peakGpuFrameBytes = 0;
    uint64_t peakQueueBytes = 0, renderedFrames = 0, readbackBytes = 0;
};

struct ExportTargetResult {
    std::string path;
    bool committed = false;
    std::string error;
    std::string encoder;
    std::optional<uint64_t> encoderLuid;
};

// First fatal termination cause with the context needed to classify recovery.
// A later cancellation or cleanup error must not overwrite these fields.
struct ExportFailure {
    std::string stage;
    int target = -1;       // -1: session level, otherwise target index
    std::string stream;    // "video", audio stream id, or empty
    int64_t position = -1; // output frame or first sample, -1 when unknown
    int nativeError = 0;
    NativeOperation operation = NativeOperation::Unknown;
    InputAcceptance acceptance = InputAcceptance::NotApplicable;
    std::string message;
};

struct ExportResult {
    ExportState state = ExportState::Idle;
    std::string outputPath;
    std::string stage;
    std::string error;
    int nativeError = 0;
    std::vector<std::string> warnings;
    std::vector<ExportTargetResult> targets;
    std::vector<ExportFailure> failures;
    ExportProgress statistics;

    bool succeeded() const {
        return state == ExportState::Succeeded;
    }
};

struct ExportCallbacks {
    std::function<void(const ExportProgress&)> progress;
    std::function<void(const ExportResult&)> finished;
};
} // namespace heisenberg
