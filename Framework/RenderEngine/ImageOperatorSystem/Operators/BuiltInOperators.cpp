#include "BuiltInOperators.hpp"

namespace heisenberg::ImageOperatorSystem {

void registerBuiltInOperators(OperatorRegistry& registry) {
    registerExposure(registry);
    registerLogGrade(registry);
    registerGaussianBlur(registry);
    registerNormalBlend(registry);
    registerTemporalDenoise(registry);
}

} // namespace heisenberg::ImageOperatorSystem
