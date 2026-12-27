#pragma once

#include <Composition/CompositionPlan.hpp>
#include <Composition/EffectGraph/EffectGraph.hpp>
#include <Export/Configuration/ExportConfiguration.hpp>

namespace heisenberg {
struct ExportSessionConfig {
    CompositionPlan plan;
    std::optional<effects::EffectGraph> effectGraph;
    ExportConfiguration output;
    std::vector<std::string> protectedPaths;
    std::string preparationError;
};
} // namespace heisenberg
