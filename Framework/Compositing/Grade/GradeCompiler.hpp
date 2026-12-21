#pragma once

#include <Models/Clip.hpp>
#include "LutLibrary.hpp"
#include <map>
#include <Common/GpuProgram.hpp>
#include <Compositing/EffectGraph/EffectGraph.hpp>
#include <string>
#include <vector>

namespace heisenberg::renderer::color { class ColorConfiguration; }

namespace heisenberg::grade {

enum class GradeDomain { ACEScg, ACEScct };

struct GradeDiagnostic {
    std::string code;
    std::string effectId;
    std::string parameter;
    std::string message;
};

struct ParameterUpdate {
    effects::EffectNodeId nodeId = 0;
    effects::EffectParameter parameters;
};

struct GraphStage {
    GradeDomain domain = GradeDomain::ACEScg;
    std::string colorSpace;
    effects::EffectGraph document;
    std::vector<ParameterUpdate> parameterUpdates;
    std::string topologyKey;
};

struct ProgramUpdate {
    effects::EffectNodeId nodeId = 0;
    std::shared_ptr<const effects::GpuProgram> program;
};

struct CompiledGrade {
    // Stages describe effect domains; execution uses the single complete DAG.
    std::vector<GraphStage> stages;
    effects::EffectGraph document;
    std::vector<ParameterUpdate> parameterUpdates;
    std::vector<ProgramUpdate> programUpdates;
    std::string topologyKey;
    std::vector<GradeDiagnostic> diagnostics;

    bool neutral() const {
        return stages.empty();
    }
};

struct GradeCompileOptions {
    bool strict = true;
};

class GradeCompiler {
public:
    static bool compile(const Clip& clip, int64_t clipLocalFrame,
                        CompiledGrade& output, std::string* error = nullptr,
                        GradeCompileOptions options = {},
                        renderer::color::ColorConfiguration* colorPipeline = nullptr,
                        const std::map<std::string, LutLibrary::Snapshot>* lutAssets = nullptr);
};

} // namespace heisenberg::grade
