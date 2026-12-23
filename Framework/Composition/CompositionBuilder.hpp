#pragma once

#include "CompositionPlan.hpp"
#include <Models/MediaManifest.hpp>
#include <Models/Timeline.hpp>

namespace heisenberg {

class ProjectSnapshot;

class CompositionBuilder {
public:
    static bool build(const Timeline& timeline, const MediaManifest& manifest,
                      const std::string& projectDir, CompositionPlan& result,
                      std::string* error = nullptr);
    static bool build(const Timeline& timeline, const MediaManifest& manifest,
                      const std::string& projectDir, const ColorSettings& colorSettings,
                      CompositionPlan& result, std::string* error = nullptr);
    static bool build(const ProjectSnapshot& snapshot, CompositionPlan& result,
                      std::string* error = nullptr);
    // Derive a preview snapshot without modifying the decoder's immutable plan.
    static std::shared_ptr<const CompositionPlan> withClipEffects(
        const CompositionPlan& plan, const std::string& clipId, std::optional<JsonValue> effects);
};

} // namespace heisenberg
