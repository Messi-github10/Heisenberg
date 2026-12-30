#pragma once

#include <Common/VideoFrame.hpp>
#include <Composition/CompositionExecutor.hpp>
#include <Models/TimelineSettings.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace heisenberg::renderer {

struct RenderRequest {
    const CompositionPlan* plan = nullptr;
    std::shared_ptr<const CompositionPlan> immutablePlan;
    std::shared_ptr<VideoFrame> source;
    std::vector<CompositionVideoLayer> layers;
    TimelineSettings settings = TimelineSettings::hd1080p24();
    int64_t targetFrame = 0;
    int64_t clipLocalFrame = 0;
    std::string clipId;
    bool sourceMode = false;
    bool blank = false;
    bool strict = false;
    std::vector<std::string>* diagnostics = nullptr;
    std::string inputColorSpace;
    std::string sourceId;
    bool requireResolvedInput = false;
    // An ephemeral render choice. Never mutate timeline or export settings.
    unsigned previewDivisor = 1;

    struct PreviewStatus {
        bool resourceBusy = false;
    };

    PreviewStatus* preview = nullptr;
};

} // namespace heisenberg::renderer
