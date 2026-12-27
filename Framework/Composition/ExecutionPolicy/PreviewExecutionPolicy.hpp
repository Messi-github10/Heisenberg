#pragma once

#include "IExecutionPolicy.hpp"

namespace heisenberg {
class PreviewExecutionPolicy final : public IExecutionPolicy {
  public:
    double sourceTolerance(double timelineSeconds, double speed) const override;

    bool allowSubstitution() const override {
        return true;
    }
};
} // namespace heisenberg
