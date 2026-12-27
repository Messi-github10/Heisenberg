#include "ExportExecutionPolicy.hpp"

#include <cmath>

namespace heisenberg {
double ExportExecutionPolicy::sourceTolerance(double, double) const {
    return 0;
}
} // namespace heisenberg
