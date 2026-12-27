#include "OperatorPreparation.hpp"

#include <cmath>
#include <stdexcept>

namespace heisenberg::ImageOperatorSystem {

ParameterValues normalizeParameters(const OperatorDefinition& definition, const ParameterValues& sampled) {
    ParameterValues result;
    for (const auto& p : definition.parameters) {
        const auto it = sampled.find(p.name);
        auto value = it == sampled.end() ? p.defaultValue : it->second;
        if (p.type == ParameterType::Number && std::holds_alternative<int64_t>(value)) {
            value = double(std::get<int64_t>(value));
        }
        const bool number = p.type == ParameterType::Number;
        const bool integer = p.type == ParameterType::Integer;
        if (!((number && std::holds_alternative<double>(value)) ||
              (integer && std::holds_alternative<int64_t>(value)) ||
              (p.type == ParameterType::Boolean && std::holds_alternative<bool>(value)) ||
              (p.type == ParameterType::String && std::holds_alternative<std::string>(value)))) {
            throw std::invalid_argument("Invalid parameter type: " + p.name);
        }
        if (number || integer) {
            const double n = number ? std::get<double>(value) : double(std::get<int64_t>(value));
            if (!std::isfinite(n) || (p.minimum && n < *p.minimum) || (p.maximum && n > *p.maximum)) {
                throw std::invalid_argument("Parameter out of range: " + p.name);
            }
        } else if (p.minimum || p.maximum) {
            throw std::invalid_argument("Range on non-numeric parameter: " + p.name);
        }
        result.emplace(p.name, std::move(value));
    }
    for (const auto& [name, _] : sampled) {
        if (!result.contains(name)) {
            throw std::invalid_argument("Unknown parameter: " + name);
        }
    }
    return result;
}

} // namespace heisenberg::ImageOperatorSystem
