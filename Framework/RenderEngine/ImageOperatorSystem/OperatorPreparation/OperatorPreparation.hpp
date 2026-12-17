#pragma once
#include "../OperatorDefinition/OperatorDefinition.hpp"

namespace heisenberg::RenderHardwareInterface { struct DriverCapabilities; }

namespace heisenberg::ImageOperatorSystem {

enum class Quality { Preview, Final };

struct PreparationContext {
    Quality quality = Quality::Final;
    // Optional caller-owned snapshot. Never retained by the prepared frame.
    const RenderHardwareInterface::DriverCapabilities* capabilities = nullptr;
};

struct OperatorInstance {
    std::string id;
    uint32_t version = 1;
    ParameterValues parameters;
};

// Value-owned, safe to share across workers even after destroying the registry.
struct PreparedOperator {
    const std::string id;
    const uint32_t version;
    const ParameterValues parameters;
    const bool bypass;
    const Quality quality;
    const std::string program;
private:
    friend class ImageOperator;
    PreparedOperator(const OperatorDefinition& d, ParameterValues values, bool skip,
                     Quality selectedQuality, std::string selectedProgram)
        : id(d.id), version(d.version), parameters(std::move(values)), bypass(skip),
          quality(selectedQuality), program(std::move(selectedProgram)) {}
};

ParameterValues normalizeParameters(const OperatorDefinition&, const ParameterValues& sampled);

} // namespace heisenberg::ImageOperatorSystem
