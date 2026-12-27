#include "EffectGraph.hpp"
#include "EffectManifest.hpp"

#include <RenderEngine/ImageOperatorSystem/OperatorRegistry/OperatorRegistry.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace heisenberg::effects {
namespace {

using json = nlohmann::json;

struct PinCounts {
    int32_t inputs = 0;
    int32_t outputs = 0;
};

namespace ios = ImageOperatorSystem;

// Project files keep stable v1 identifiers. Resolve their schema through
// the same registry used by the frame compiler, without loading a backend.
const ios::OperatorDefinition* definition(std::string_view id) {
    static const auto registry = [] {
        ios::OperatorRegistry ops;
        ios::registerBuiltInOperators(ops);
        return ops;
    }();
    if (id == "grade_exposure_acescg") {
        id = "color.exposure";
    } else if (id == "grade_contrast_acescct") {
        id = "color.contrast";
    } else if (id == "grade_saturation_acescct") {
        id = "color.saturation";
    } else if (id == "grade_gaussian_blur_acescg") {
        id = "filter.gaussian_blur";
    } else if (id != "blend.normal") {
        return nullptr;
    }
    return &registry.find(id).definition();
}

std::string projectKey(const std::string& name) {
    if (name == "ev") {
        return "exposure";
    }
    if (name == "radius") {
        return "blurRadius";
    }
    return name;
}

EffectParameter defaults(const ios::OperatorDefinition& d) {
    EffectParameter result;
    for (const auto& p : d.parameters) {
        if (p.type == ios::ParameterType::Integer) {
            result.emplace(projectKey(p.name), int32_t(std::get<int64_t>(p.defaultValue)));
        } else {
            result.emplace(projectKey(p.name), float(std::get<double>(p.defaultValue)));
        }
    }
    return result;
}

PinCounts pinCounts(const EffectNodeDesc& node) {
    if (node.filterId == "input") {
        return {0, 1};
    }
    if (node.filterId == "output") {
        return {1, 0};
    }
    if (node.filterId == "program") {
        return {1, 1};
    }
    if (node.extension) {
        return {int32_t(node.extension->inputs.size()), node.extension->outputs};
    }
    PinCounts counts;
    if (const auto* d = definition(node.filterId)) {
        for (const auto& port : d->ports) {
            ++(port.direction == ios::PortDirection::Input ? counts.inputs : counts.outputs);
        }
    }
    return counts;
}

bool parameterMatches(const EffectNodeDesc& node) {
    if (node.filterId == "program") {
        return node.program && !node.program->cacheId.empty() && !node.program->shaderText.empty() &&
               !node.program->functionName.empty() && node.inputContract && node.outputContract &&
               node.parameter.empty();
    }
    if (node.program) {
        return false;
    }
    if (node.extension) {
        return node.extension->id == node.filterId && node.extension->accepts(node.parameter);
    }
    if (node.filterId == "input" || node.filterId == "output") {
        return node.parameter.empty();
    }
    const auto* d = definition(node.filterId);
    if (!d || d->parameters.size() != node.parameter.size()) {
        return false;
    }
    for (const auto& param : d->parameters) {
        auto it = node.parameter.find(projectKey(param.name));
        if (it == node.parameter.end()) {
            return false;
        }
        auto& v = it->second;
        if (param.type == ios::ParameterType::Integer ? !std::holds_alternative<int32_t>(v)
                                                      : !std::holds_alternative<float>(v)) {
            return false;
        }
        const auto number = std::visit([](auto x) { return double(x); }, v);
        if (!std::isfinite(number) || (param.minimum && number < *param.minimum) ||
            (param.maximum && number > *param.maximum)) {
            return false;
        }
    }
    return true;
}

struct NodePinHash {
    size_t operator()(const NodePin& pin) const {
        const size_t nodeHash = std::hash<uint64_t>{}(pin.nodeId);
        const size_t pinHash = std::hash<int32_t>{}(pin.pinIndex);
        return nodeHash ^ (pinHash + 0x9e3779b9u + (nodeHash << 6) + (nodeHash >> 2));
    }
};

void setError(std::string* error, const char* message) {
    if (error) {
        *error = message;
    }
}

void setError(std::string* error, const std::string& message) {
    if (error) {
        *error = message;
    }
}

const json& jsonField(const json& object, const char* key) {
    static const json missing;
    const auto it = object.find(key);
    return it == object.end() ? missing : *it;
}

bool readNodeId(const json& object, const char* key, EffectNodeId& result, std::string* error) {
    const json& value = jsonField(object, key);
    const double number = value.is_number() ? value.get<double>() : -1.0;
    if (!value.is_number() || number < 1.0 || number > 9007199254740991.0 || std::floor(number) != number) {
        setError(error, std::string("JSON field '") + key + "' must be a positive integer");
        return false;
    }
    result = static_cast<EffectNodeId>(number);
    return true;
}

bool readPin(const json& object, const char* key, int32_t& result, std::string* error) {
    const json& value = jsonField(object, key);
    const double number = value.is_number() ? value.get<double>() : -1.0;
    if (!value.is_number() || number < 0.0 ||
        number > static_cast<double>(std::numeric_limits<int32_t>::max()) || std::floor(number) != number) {
        setError(error, std::string("JSON field '") + key + "' must be a nonnegative integer");
        return false;
    }
    result = static_cast<int32_t>(number);
    return true;
}

bool readNodePin(const json& edgeObject, const char* key, NodePin& result, std::string* error) {
    const json& value = jsonField(edgeObject, key);
    if (!value.is_object()) {
        setError(error, std::string("JSON field '") + key + "' must be an object");
        return false;
    }
    return readNodeId(value, "nodeId", result.nodeId, error) &&
           readPin(value, "pinIndex", result.pinIndex, error);
}

bool readFiniteFloat(
    const json& object,
    const char* key,
    float defaultValue,
    float& result,
    std::string* error
) {
    const json& value = jsonField(object, key);
    if (value.is_null() && !object.contains(key)) {
        result = defaultValue;
        return true;
    }
    const double number = value.is_number() ? value.get<double>() : std::numeric_limits<double>::quiet_NaN();
    if (!value.is_number() || !std::isfinite(number) ||
        number < -static_cast<double>(std::numeric_limits<float>::max()) ||
        number > static_cast<double>(std::numeric_limits<float>::max())) {
        setError(error, std::string("JSON field '") + key + "' must be a finite number");
        return false;
    }
    result = static_cast<float>(number);
    return true;
}

bool parseParameter(
    const EffectNodeDesc& node,
    const json& object,
    EffectParameter& result,
    std::string* error
) {
    const auto& filterId = node.filterId;
    if (filterId == "input" || filterId == "output") {
        result.clear();
        if (!object.empty()) {
            setError(error, "Graph endpoints cannot have parameters");
            return false;
        }
        return true;
    }
    const auto* d = definition(filterId);
    if (!d && !node.extension) {
        return false;
    }
    result = node.extension ? node.extension->defaults() : defaults(*d);
    for (const auto& [name, value] : object.items()) {
        auto it = result.find(name);
        // v1 ignores fields from newer editors and hidden pass uniforms.
        if (it == result.end()) {
            continue;
        }
        if (std::holds_alternative<bool>(it->second) && value.is_boolean()) {
            it->second = value.get<bool>();
            continue;
        }
        if (std::holds_alternative<bool>(it->second) || !value.is_number()) {
            setError(error, "Invalid effect parameter: " + name);
            return false;
        }
        const double n = value.get<double>();
        if (std::holds_alternative<int32_t>(it->second)) {
            if (n < INT32_MIN || n > INT32_MAX || n != std::floor(n)) {
                setError(error, "Expected integral parameter: " + name);
                return false;
            }
            it->second = int32_t(n);
        } else {
            if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max()) {
                setError(error, "Invalid numeric parameter: " + name);
                return false;
            }
            it->second = float(n);
        }
    }
    return true;
}

} // namespace

int32_t EffectNodeDesc::inputCount() const {
    return pinCounts(*this).inputs;
}

int32_t EffectNodeDesc::outputCount() const {
    return pinCounts(*this).outputs;
}

std::string EffectNodeDesc::displayName() const {
    if (extension) {
        return extension->name;
    }
    if (program) {
        return program->functionName;
    }
    if (auto* op = definition(filterId)) {
        return op->displayName;
    }
    return filterId;
}

std::optional<size_t> EffectGraph::indexOf(EffectNodeId id) const {
    if (auto* n = findNode(id)) {
        return size_t(n - nodes_.data());
    }
    return {};
}

ImageOperatorSystem::OperatorInstance toOperator(const EffectNodeDesc& node) {
    auto* d = definition(node.filterId);
    if (!d || !parameterMatches(node)) {
        throw std::invalid_argument("Invalid effect " + node.filterId);
    }
    ios::OperatorInstance instance{d->id, d->version};
    for (const auto& p : d->parameters) {
        const auto& v = node.parameter.at(projectKey(p.name));
        if (auto* n = std::get_if<float>(&v)) {
            instance.parameters[p.name] = double(*n);
        } else {
            instance.parameters[p.name] = int64_t(std::get<int32_t>(v));
        }
    }
    return instance;
}

EffectGraph EffectGraph::emptyStage(GraphImageContract contract) {
    EffectGraph result;
    EffectNodeDesc input{kEffectInputNodeId, "input", {}, {}};
    EffectNodeDesc output{kEffectOutputNodeId, "output", {}, {}};
    input.outputContract = contract;
    output.inputContract = contract;
    result.nodes_.push_back(std::move(input));
    result.nodes_.push_back(std::move(output));
    return result;
}

EffectGraph EffectGraph::passthrough(GraphImageContract contract) {
    auto result = emptyStage(contract);
    result.connect({kEffectInputNodeId, 0}, {kEffectOutputNodeId, 0});
    return result;
}

bool EffectGraph::loadManifest(const std::string& path, std::string* error) {
    try {
        library_ = std::make_shared<EffectManifest>(std::filesystem::u8path(path));
        return true;
    } catch (const std::exception& ex) {
        setError(error, ex.what());
        return false;
    }
}

bool EffectGraph::loadFromJsonFile(const std::string& path, std::string* error) {
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file) {
        setError(error, "Failed to open effect graph JSON '" + path + "'");
        return false;
    }

    return loadFromJson(file, error);
}

bool EffectGraph::loadFromJson(std::istream& file, std::string* error) {
    if (error) {
        error->clear();
    }
    json root;
    try {
        root = json::parse(file);
    } catch (const json::exception& parseError) {
        setError(error, std::string("Invalid effect graph JSON: ") + parseError.what());
        return false;
    }
    if (!root.is_object()) {
        setError(error, "Invalid effect graph JSON: root must be an object");
        return false;
    }

    EffectGraph parsed;
    parsed.library_ = library_;
    parsed.projectV1_ = true;
    const json& versionValue = jsonField(root, "version");
    const int version = versionValue == 1 ? 1 : -1;
    if (version != 1) {
        setError(error, "Unsupported effect graph JSON version");
        return false;
    }
    parsed.version_ = static_cast<uint32_t>(version);

    const json& nodesValue = jsonField(root, "nodes");
    const json& edgesValue = jsonField(root, "edges");
    if (!nodesValue.is_array() || !edgesValue.is_array()) {
        setError(error, "effect graph JSON requires nodes and edges arrays");
        return false;
    }

    EffectNodeId maximumNodeId = 2;
    for (const json& nodeValue : nodesValue) {
        if (!nodeValue.is_object()) {
            setError(error, "Every effect graph node must be an object");
            return false;
        }
        const json& nodeObject = nodeValue;
        EffectNodeDesc node;
        if (!readNodeId(nodeObject, "id", node.id, error)) {
            return false;
        }
        const json& filterValue = nodeObject.contains("filterId") ? jsonField(nodeObject, "filterId")
                                                                  : jsonField(nodeObject, "type");
        if (!filterValue.is_string()) {
            setError(error, "Missing filter id");
            return false;
        }
        node.filterId = filterValue.get<std::string>();
        if (node.filterId != "input" && node.filterId != "output" && !definition(node.filterId)) {
            if (!parsed.library_) {
                try {
                    parsed.library_ = std::make_shared<EffectManifest>(EffectManifest::installed());
                } catch (const std::exception& ex) {
                    setError(error, "Unregistered filter " + node.filterId + ": " + ex.what());
                    return false;
                }
            }
            node.extension = parsed.library_->find(node.filterId);
            if (!node.extension || node.filterId == "program") {
                setError(error, "Unregistered filter " + node.filterId);
                return false;
            }
        }
        for (auto key : {"enabled", "visible"}) {
            if (nodeObject.contains(key) && !nodeObject.at(key).is_boolean()) {
                setError(error, "Invalid effect switch");
                return false;
            }
        }
        node.enabled = nodeObject.value("enabled", true);
        node.visible = nodeObject.value("visible", true);
        const json& parametersValue = jsonField(nodeObject, "parameters");
        if (nodeObject.contains("parameters") && !parametersValue.is_object()) {
            setError(error, "effect graph node parameters must be an object");
            return false;
        }
        const json emptyObject = json::object();
        if (!parseParameter(
                node, parametersValue.is_object() ? parametersValue : emptyObject, node.parameter, error
            )) {
            return false;
        }
        const json& positionValue = jsonField(nodeObject, "position");
        if (nodeObject.contains("position") && !positionValue.is_object()) {
            setError(error, "effect graph node position must be an object");
            return false;
        }
        const json& position = positionValue.is_object() ? positionValue : emptyObject;
        if (!readFiniteFloat(position, "x", 0.0f, node.position.x, error) ||
            !readFiniteFloat(position, "y", 0.0f, node.position.y, error)) {
            return false;
        }
        parsed.nodes_.push_back(std::move(node));
        maximumNodeId = std::max(maximumNodeId, parsed.nodes_.back().id);
    }

    for (const json& edgeValue : edgesValue) {
        if (!edgeValue.is_object()) {
            setError(error, "Every effect graph edge must be an object");
            return false;
        }
        GraphEdge edge;
        if (!readNodePin(edgeValue, "output", edge.output, error) ||
            !readNodePin(edgeValue, "input", edge.input, error)) {
            return false;
        }
        parsed.edges_.push_back(edge);
    }

    if (maximumNodeId == std::numeric_limits<EffectNodeId>::max()) {
        setError(error, "effect graph node ID space is exhausted");
        return false;
    }
    parsed.nextNodeId_ = maximumNodeId + 1;
    if (!parsed.validate(error)) {
        return false;
    }
    *this = std::move(parsed);
    return true;
}

EffectNodeDesc* EffectGraph::findNode(EffectNodeId nodeId) {
    const auto found = std::find_if(nodes_.begin(), nodes_.end(), [nodeId](const EffectNodeDesc& node) {
        return node.id == nodeId;
    });
    return found == nodes_.end() ? nullptr : &*found;
}

const EffectNodeDesc* EffectGraph::findNode(EffectNodeId nodeId) const {
    const auto found = std::find_if(nodes_.begin(), nodes_.end(), [nodeId](const EffectNodeDesc& node) {
        return node.id == nodeId;
    });
    return found == nodes_.end() ? nullptr : &*found;
}

EffectNodeId EffectGraph::addNode(
    std::string filterId,
    EffectParameter parameter,
    EffectPosition position,
    std::optional<GraphImageContract> inputContract,
    std::optional<GraphImageContract> outputContract
) {
    if (filterId == "input" || filterId == "output") {
        return 0;
    }

    const auto* descriptor = definition(filterId);
    auto extension = !descriptor && library_ ? library_->find(filterId) : nullptr;
    if (!descriptor && !extension && !library_) {
        try {
            library_ = std::make_shared<EffectManifest>(EffectManifest::installed());
            extension = library_->find(filterId);
        } catch (const std::exception&) {
            return 0;
        }
    }
    if (!descriptor && !extension) {
        return 0;
    }
    EffectParameter merged = extension ? extension->defaults() : defaults(*descriptor);
    for (auto& [name, value] : parameter) {
        if (!merged.contains(name)) {
            if (projectV1_) {
                continue;
            }
            return 0;
        }
        merged[name] = std::move(value);
    }
    parameter = std::move(merged);

    EffectNodeDesc node;
    node.id = nextNodeId_;
    node.filterId = std::move(filterId);
    node.extension = std::move(extension);
    node.parameter = std::move(parameter);
    node.position = position;
    node.inputContract = inputContract;
    node.outputContract = outputContract;
    if (!parameterMatches(node)) {
        return 0;
    }
    nodes_.push_back(std::move(node));
    return nextNodeId_++;
}

EffectNodeId EffectGraph::addProgramNode(
    std::shared_ptr<const GpuProgram> program,
    GraphImageContract inputContract,
    GraphImageContract outputContract,
    EffectPosition position
) {
    EffectNodeDesc node;
    node.id = nextNodeId_;
    node.filterId = "program";
    node.program = std::move(program);
    node.inputContract = inputContract;
    node.outputContract = outputContract;
    node.position = position;
    if (!parameterMatches(node)) {
        return 0;
    }
    nodes_.push_back(std::move(node));
    return nextNodeId_++;
}

bool EffectGraph::removeNode(EffectNodeId nodeId) {
    if (nodeId == kEffectInputNodeId || nodeId == kEffectOutputNodeId) {
        return false;
    }
    const auto found = std::find_if(nodes_.begin(), nodes_.end(), [nodeId](const EffectNodeDesc& node) {
        return node.id == nodeId;
    });
    if (found == nodes_.end()) {
        return false;
    }
    nodes_.erase(found);
    std::erase_if(edges_, [nodeId](const GraphEdge& edge) {
        return edge.output.nodeId == nodeId || edge.input.nodeId == nodeId;
    });
    return true;
}

bool EffectGraph::wouldCreateCycle(EffectNodeId fromNode, EffectNodeId toNode) const {
    std::vector<EffectNodeId> pending{toNode};
    std::unordered_set<EffectNodeId> visited;
    while (!pending.empty()) {
        const EffectNodeId current = pending.back();
        pending.pop_back();
        if (current == fromNode) {
            return true;
        }
        if (!visited.insert(current).second) {
            continue;
        }
        for (const GraphEdge& edge : edges_) {
            if (edge.output.nodeId == current) {
                pending.push_back(edge.input.nodeId);
            }
        }
    }
    return false;
}

bool EffectGraph::connect(NodePin output, NodePin input) {
    const EffectNodeDesc* source = findNode(output.nodeId);
    const EffectNodeDesc* destination = findNode(input.nodeId);
    if (!source || !destination || output.nodeId == input.nodeId) {
        return false;
    }
    const PinCounts sourcePins = pinCounts(*source);
    const PinCounts destinationPins = pinCounts(*destination);
    if (output.pinIndex < 0 || output.pinIndex >= sourcePins.outputs || input.pinIndex < 0 ||
        input.pinIndex >= destinationPins.inputs) {
        return false;
    }
    const auto occupied = std::find_if(edges_.begin(), edges_.end(), [input](const GraphEdge& edge) {
        return edge.input == input;
    });
    if (occupied != edges_.end() || wouldCreateCycle(output.nodeId, input.nodeId)) {
        return false;
    }
    edges_.push_back({output, input});
    return true;
}

bool EffectGraph::disconnect(NodePin output, NodePin input) {
    const auto found = std::find_if(edges_.begin(), edges_.end(), [output, input](const GraphEdge& edge) {
        return edge.output == output && edge.input == input;
    });
    if (found == edges_.end()) {
        return false;
    }
    edges_.erase(found);
    return true;
}

bool EffectGraph::setProgram(EffectNodeId id, std::shared_ptr<const GpuProgram> program) {
    auto* node = findNode(id);
    if (!node || !node->program || !program || node->program->cacheId != program->cacheId ||
        node->program->functionName != program->functionName ||
        node->program->shaderText != program->shaderText ||
        node->program->uniformData.size() != program->uniformData.size()) {
        return false;
    }
    node->program = std::move(program);
    return true;
}

bool EffectGraph::updateParameter(EffectNodeId nodeId, EffectParameter parameter) {
    EffectNodeDesc* node = findNode(nodeId);
    if (!node || node->filterId == "input" || node->filterId == "output") {
        return false;
    }
    if (node->program) {
        return false;
    }
    auto merged = node->parameter;
    for (auto& [name, value] : parameter) {
        if (!merged.contains(name)) {
            if (projectV1_) {
                continue;
            }
            return false;
        }
        merged[name] = std::move(value);
    }
    EffectNodeDesc candidate = *node;
    candidate.parameter = std::move(merged);
    if (!parameterMatches(candidate)) {
        return false;
    }
    node->parameter = std::move(candidate.parameter);
    return true;
}

bool EffectGraph::moveNode(EffectNodeId nodeId, EffectPosition position) {
    EffectNodeDesc* node = findNode(nodeId);
    if (!node || !std::isfinite(position.x) || !std::isfinite(position.y)) {
        return false;
    }
    node->position = position;
    return true;
}

namespace {
bool canBypass(const EffectNodeDesc& node) {
    auto ports = pinCounts(node);
    return ports.inputs == 1 && ports.outputs == 1 &&
           node.inputContract.value_or(kWorkingImageContract) ==
               node.outputContract.value_or(kWorkingImageContract);
}
} // namespace

bool EffectGraph::setEnabled(EffectNodeId id, bool enabled) {
    auto* n = findNode(id);
    if (!n || (!enabled && !canBypass(*n))) {
        return false;
    }
    n->enabled = enabled;
    return true;
}

bool EffectGraph::setVisible(EffectNodeId id, bool visible) {
    auto* n = findNode(id);
    if (!n || (!visible && !canBypass(*n))) {
        return false;
    }
    n->visible = visible;
    return true;
}

bool EffectGraph::validate(std::string* error) const {
    std::unordered_map<EffectNodeId, const EffectNodeDesc*> nodesById;
    for (const EffectNodeDesc& node : nodes_) {
        if (node.id == 0 || !nodesById.emplace(node.id, &node).second) {
            setError(error, "effect graph node IDs must be unique and nonzero");
            return false;
        }
        if (!node.active() && !canBypass(node)) {
            setError(error, "Disabled effect cannot forward its input");
            return false;
        }
        if (!parameterMatches(node)) {
            setError(error, "effect graph node parameter type does not match its filter type");
            return false;
        }
    }

    const auto inputFound = nodesById.find(kEffectInputNodeId);
    const auto outputFound = nodesById.find(kEffectOutputNodeId);
    if (inputFound == nodesById.end() || inputFound->second->filterId != "input" ||
        outputFound == nodesById.end() || outputFound->second->filterId != "output") {
        setError(error, "effect graph requires its fixed input and output nodes");
        return false;
    }

    std::unordered_map<EffectNodeId, int32_t> indegree;
    std::unordered_map<EffectNodeId, std::vector<EffectNodeId>> outgoing;
    std::unordered_map<EffectNodeId, std::vector<EffectNodeId>> incoming;
    std::unordered_set<NodePin, NodePinHash> occupiedInputs;
    for (const auto& [nodeId, node] : nodesById) {
        static_cast<void>(node);
        indegree[nodeId] = 0;
    }

    for (const GraphEdge& edge : edges_) {
        const auto source = nodesById.find(edge.output.nodeId);
        const auto destination = nodesById.find(edge.input.nodeId);
        if (source == nodesById.end() || destination == nodesById.end() ||
            edge.output.nodeId == edge.input.nodeId) {
            setError(error, "effect graph edge references an invalid node");
            return false;
        }
        const PinCounts sourcePins = pinCounts(*source->second);
        const PinCounts destinationPins = pinCounts(*destination->second);
        if (edge.output.pinIndex < 0 || edge.output.pinIndex >= sourcePins.outputs ||
            edge.input.pinIndex < 0 || edge.input.pinIndex >= destinationPins.inputs) {
            setError(error, "effect graph edge references an invalid pin");
            return false;
        }
        if (source->second->outputContract || destination->second->inputContract ||
            source->second->filterId == "input" || destination->second->filterId == "output") {
            const auto sourceContract = source->second->outputContract.value_or(kWorkingImageContract);
            const auto destinationContract =
                destination->second->inputContract.value_or(kWorkingImageContract);
            if (sourceContract != destinationContract) {
                setError(error, "effect graph edge image contracts do not match");
                return false;
            }
        }
        if (!occupiedInputs.insert(edge.input).second) {
            setError(error, "effect graph input pin has more than one connection");
            return false;
        }
        ++indegree[edge.input.nodeId];
        outgoing[edge.output.nodeId].push_back(edge.input.nodeId);
        incoming[edge.input.nodeId].push_back(edge.output.nodeId);
    }

    for (const auto& [nodeId, node] : nodesById) {
        const PinCounts pins = pinCounts(*node);
        for (int32_t pin = 0; pin < pins.inputs; ++pin) {
            if (!occupiedInputs.contains({nodeId, pin})) {
                setError(error, "effect graph has an unconnected input pin");
                return false;
            }
        }
    }

    std::queue<EffectNodeId> ready;
    for (const auto& [nodeId, count] : indegree) {
        if (count == 0) {
            ready.push(nodeId);
        }
    }
    size_t visitedCount = 0;
    while (!ready.empty()) {
        const EffectNodeId current = ready.front();
        ready.pop();
        ++visitedCount;
        for (EffectNodeId next : outgoing[current]) {
            if (--indegree[next] == 0) {
                ready.push(next);
            }
        }
    }
    if (visitedCount != nodes_.size()) {
        setError(error, "effect graph contains a cycle");
        return false;
    }

    std::unordered_set<EffectNodeId> reachableFromInput;
    std::vector<EffectNodeId> pending{kEffectInputNodeId};
    while (!pending.empty()) {
        const EffectNodeId current = pending.back();
        pending.pop_back();
        if (!reachableFromInput.insert(current).second) {
            continue;
        }
        for (EffectNodeId next : outgoing[current]) {
            pending.push_back(next);
        }
    }

    std::unordered_set<EffectNodeId> reachesOutput;
    pending = {kEffectOutputNodeId};
    while (!pending.empty()) {
        const EffectNodeId current = pending.back();
        pending.pop_back();
        if (!reachesOutput.insert(current).second) {
            continue;
        }
        for (EffectNodeId previous : incoming[current]) {
            pending.push_back(previous);
        }
    }
    if (reachableFromInput.size() != nodes_.size() || reachesOutput.size() != nodes_.size()) {
        setError(error, "Every effect graph node must be reachable from input and lead to output");
        return false;
    }
    return true;
}

} // namespace heisenberg::effects
