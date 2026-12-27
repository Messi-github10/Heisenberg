#include "PreviewExecutionPolicy.hpp"

#include <cmath>

namespace heisenberg {
double PreviewExecutionPolicy::sourceTolerance(double timelineSeconds, double speed) const {
    const double seconds = timelineSeconds * speed;
    return std::isfinite(seconds) && seconds > 0 ? seconds : 0;
}
} // namespace heisenberg
