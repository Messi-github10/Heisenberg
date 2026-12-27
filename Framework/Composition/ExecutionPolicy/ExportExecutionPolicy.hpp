#pragma once

#include "IExecutionPolicy.hpp"

namespace heisenberg {
class ExportExecutionPolicy final : public IExecutionPolicy {
  public:
    double sourceTolerance(double timelineSeconds, double speed) const override;

    bool allowSubstitution() const override {
        return false;
    }
};
} // namespace heisenberg
