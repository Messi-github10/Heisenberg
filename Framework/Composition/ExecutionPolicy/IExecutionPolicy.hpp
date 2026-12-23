#pragma once
#include <MultiMedia/MediaSource/MediaSourceTypes.hpp>

namespace heisenberg {

class IExecutionPolicy {
public:
    virtual ~IExecutionPolicy() = default;
    virtual double sourceTolerance(double timelineSeconds, double speed) const = 0;
    virtual bool allowSubstitution() const = 0;
};

} // namespace heisenberg
