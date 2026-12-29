#pragma once

#include "ColorConfiguration.hpp"
#include "TransformPlan.hpp"

namespace heisenberg::renderer::color {

// Source and destination decisions are independent of the graphics API.
// The render graph consumes the compiled program, never the OCIO handles.
class ColorTransformPipeline : public ColorConfiguration {
  public:
    using ColorConfiguration::ColorConfiguration;
    ColorProcessor inputProcessor(const LayerInput& input) const;
    ColorProcessor outputProcessor(
        const ColorOutputRequest&,
        bool finishedRec709,
        ColorOutputRequest& resolved,
        TransformPlan&
    ) const;
};

} // namespace heisenberg::renderer::color
