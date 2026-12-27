#include "OperatorRegistry.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace heisenberg::ImageOperatorSystem {

void OperatorRegistry::registerOperator(std::shared_ptr<const ImageOperator> op) {
    if (!op || op->definition().id.empty() || !op->definition().version) {
        throw std::invalid_argument("Invalid image operator registration");
    }
    const auto& definition = op->definition();
    if (std::ranges::none_of(definition.ports, [](const auto& p) {
            return p.direction == PortDirection::Output;
        })) {
        throw std::invalid_argument("Missing image operator output");
    }
    std::set<std::pair<PortDirection, std::string>> ports;
    for (const auto& port : definition.ports) {
        if (port.name.empty() || !ports.emplace(port.direction, port.name).second) {
            throw std::invalid_argument("Invalid or duplicate image operator port");
        }
    }
    std::set<std::string, std::less<>> parameters;
    for (const auto& parameter : definition.parameters) {
        if (parameter.name.empty() || !parameters.insert(parameter.name).second ||
            (parameter.minimum && !std::isfinite(*parameter.minimum)) ||
            (parameter.maximum && !std::isfinite(*parameter.maximum))) {
            throw std::invalid_argument("Invalid or duplicate image operator parameter");
        }
    }
    normalizeParameters(definition, {});
    auto key = std::pair{op->definition().id, op->definition().version};
    if (!operators_.emplace(std::move(key), std::move(op)).second) {
        throw std::invalid_argument("Duplicate image operator registration");
    }
}

const ImageOperator& OperatorRegistry::find(std::string_view id, uint32_t version) const {
    auto it = operators_.find({std::string(id), version});
    if (it == operators_.end()) {
        throw std::out_of_range(
            "Unknown image operator: " + std::string(id) + " v" + std::to_string(version)
        );
    }
    return *it->second;
}

std::vector<std::reference_wrapper<const OperatorDefinition>>
OperatorRegistry::definitions(std::optional<OperatorCategory> category) const {
    std::vector<std::reference_wrapper<const OperatorDefinition>> result;
    result.reserve(operators_.size());
    for (const auto& [_, op] : operators_) {
        if (!category || op->definition().category == *category) {
            result.emplace_back(op->definition());
        }
    }
    return result;
}

OperatorInstance OperatorRegistry::create(std::string_view id, uint32_t version) const {
    const auto& d = find(id, version).definition();
    return {d.id, d.version, normalizeParameters(d, {})};
}

PreparedOperator
OperatorRegistry::prepare(const OperatorInstance& instance, PreparationContext context) const {
    return find(instance.id, instance.version).prepare(instance, context);
}

} // namespace heisenberg::ImageOperatorSystem
