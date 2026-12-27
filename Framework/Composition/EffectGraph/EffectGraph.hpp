#pragma once

#include <Common/ImageContract.hpp>
#include <RenderEngine/ImageOperatorSystem/OperatorPreparation/OperatorPreparation.hpp>
#include <Common/GpuProgram.hpp>

#include <memory>
#include <iosfwd>
#include <optional>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace heisenberg::effects {

struct EffectDefinition;
class EffectManifest;

using EffectNodeId = uint64_t;

inline constexpr EffectNodeId kEffectInputNodeId = 1;
inline constexpr EffectNodeId kEffectOutputNodeId = 2;

using EffectParameterValue = std::variant<int32_t, float, bool>;
using EffectParameter = std::unordered_map<std::string, EffectParameterValue>;

struct EffectPosition {
    float x = 0.0f;
    float y = 0.0f;
};

struct EffectNodeDesc {
    EffectNodeId id = 0;
    std::string filterId;
    EffectParameter parameter = {};
    EffectPosition position = {};
    // Runtime-only program nodes are never loaded from persisted JSON.
    std::shared_ptr<const GpuProgram> program;
    std::optional<GraphImageContract> inputContract;
    std::optional<GraphImageContract> outputContract;
    std::shared_ptr<const EffectDefinition> extension;
    bool enabled = true;
    bool visible = true;

    bool active() const {
        return enabled && visible;
    }

    std::string displayName() const;
    int32_t inputCount() const;
    int32_t outputCount() const;
};

ImageOperatorSystem::OperatorInstance toOperator(const EffectNodeDesc&);

struct NodePin {
    uint64_t nodeId = 0;
    int32_t pinIndex = -1;

    constexpr bool operator==(const NodePin&) const = default;
};

struct GraphEdge {
    NodePin output;
    NodePin input;

    constexpr bool operator==(const GraphEdge&) const = default;
};

/// Editable graph data. Stores logical connectivity independently of execution.
class EffectGraph {
  public:
    EffectGraph() = default;
    // Empty stage has fixed endpoints but no edge; passthrough is runnable.
    static EffectGraph emptyStage(GraphImageContract contract = kWorkingImageContract);
    static EffectGraph passthrough(GraphImageContract contract = kWorkingImageContract);

    // Definitions are immutable. Loading a new library never changes existing nodes.
    bool loadManifest(const std::string& path, std::string* error = nullptr);
    bool loadFromJson(std::istream&, std::string* error = nullptr);
    bool loadFromJsonFile(const std::string& path, std::string* error = nullptr);

    uint32_t version() const {
        return version_;
    }

    const std::vector<EffectNodeDesc>& nodes() const {
        return nodes_;
    }

    const std::vector<GraphEdge>& edges() const {
        return edges_;
    }

    EffectNodeId addNode(
        std::string filterId,
        EffectParameter parameter = {},
        EffectPosition position = {},
        std::optional<GraphImageContract> inputContract = {},
        std::optional<GraphImageContract> outputContract = {}
    );
    EffectNodeId addProgramNode(
        std::shared_ptr<const GpuProgram> program,
        GraphImageContract inputContract,
        GraphImageContract outputContract,
        EffectPosition position = {}
    );
    bool setProgram(EffectNodeId nodeId, std::shared_ptr<const GpuProgram> program);
    bool removeNode(EffectNodeId nodeId);
    bool connect(NodePin output, NodePin input);
    bool disconnect(NodePin output, NodePin input);
    bool updateParameter(EffectNodeId nodeId, EffectParameter parameter);
    bool moveNode(EffectNodeId nodeId, EffectPosition position);

    bool validate(std::string* error = nullptr) const;

    const EffectNodeDesc* node(EffectNodeId id) const {
        return findNode(id);
    }

    const EffectNodeDesc* nodeAt(size_t index) const {
        return index < nodes_.size() ? &nodes_[index] : nullptr;
    }

    std::optional<size_t> indexOf(EffectNodeId id) const;
    bool setEnabled(EffectNodeId, bool);
    bool setVisible(EffectNodeId, bool);

    void clearLines() {
        edges_.clear();
    }

    void clear() {
        nodes_.clear();
        edges_.clear();
        nextNodeId_ = 3;
    }

    bool projectV1() const {
        return projectV1_;
    }

    void setProjectV1(bool value) {
        projectV1_ = value;
    }

  private:
    EffectNodeDesc* findNode(EffectNodeId nodeId);
    const EffectNodeDesc* findNode(EffectNodeId nodeId) const;
    bool wouldCreateCycle(EffectNodeId fromNode, EffectNodeId toNode) const;

    std::shared_ptr<const EffectManifest> library_;
    bool projectV1_ = false;
    uint32_t version_ = 1;
    EffectNodeId nextNodeId_ = 3;
    std::vector<EffectNodeDesc> nodes_;
    std::vector<GraphEdge> edges_;
};

} // namespace heisenberg::effects
