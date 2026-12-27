#pragma once

#include <RenderEngine/ImageOperatorSystem/OperatorRegistry/OperatorRegistry.hpp>

namespace heisenberg::ImageOperatorSystem {

void registerLogGrade(OperatorRegistry&);
void registerExposure(OperatorRegistry&);
void registerGaussianBlur(OperatorRegistry&);
void registerNormalBlend(OperatorRegistry&);
void registerTemporalDenoise(OperatorRegistry&);

} // namespace heisenberg::ImageOperatorSystem
