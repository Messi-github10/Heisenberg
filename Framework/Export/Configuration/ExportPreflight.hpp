#pragma once

#include "ResolvedExportConfiguration.hpp"

#include <Export/Session/ExportSessionConfig.hpp>

namespace heisenberg {
struct PreflightIssue {
    std::string field;
    std::string reason;
    std::string target;
    std::string stream;
};

struct PendingExportCheck {
    std::string target;
    std::string stage;
    std::string condition;
};

struct PreflightReport {
    ResolvedExportConfiguration resolved;
    std::vector<PreflightIssue> errors;
    std::vector<PendingExportCheck> pending;
    std::vector<std::string> warnings;

    bool ok() const {
        return errors.empty();
    }
};

PreflightReport resolveExport(const CompositionPlan&, const ExportConfiguration&);
PreflightReport preflight(const ExportSessionConfig&);
void verifyMediaVersions(const ExportSessionConfig&);
} // namespace heisenberg
