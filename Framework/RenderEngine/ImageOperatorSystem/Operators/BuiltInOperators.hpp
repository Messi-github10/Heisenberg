#pragma once
#include "../OperatorRegistry/OperatorRegistry.hpp"

namespace heisenberg::ImageOperatorSystem {

void registerExposure(OperatorRegistry&);
void registerGaussianBlur(OperatorRegistry&);
void registerNormalBlend(OperatorRegistry&);
void registerTemporalDenoise(OperatorRegistry&);

} // namespace heisenberg::ImageOperatorSystem
