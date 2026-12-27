#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace heisenberg::ImageOperatorSystem {

using ParameterValue = std::variant<bool, int64_t, double, std::string>;
using ParameterValues = std::map<std::string, ParameterValue, std::less<>>;

enum class OperatorCategory {
    Color,
    Filter,
    Blend,
    Transform,
    Mask,
    Transition,
    Generator,
    Temporal,
    Text,
    Analysis
};
enum class PortDirection { Input, Output };
enum class ParameterType { Boolean, Integer, Number, String };

struct OperatorPort {
    std::string name;
    PortDirection direction = PortDirection::Input;
    bool required = true;
};

struct OperatorParameter {
    std::string name;
    ParameterType type = ParameterType::Number;
    ParameterValue defaultValue = 0.0;
    std::optional<double> minimum;
    std::optional<double> maximum;
    bool animatable = true;
};

struct OperatorDefinition {
    std::string id;
    uint32_t version = 1;
    std::string displayName;
    OperatorCategory category = OperatorCategory::Filter;
    std::vector<OperatorPort> ports;
    std::vector<OperatorParameter> parameters;
    bool supportsBypass = false;
};

} // namespace heisenberg::ImageOperatorSystem
