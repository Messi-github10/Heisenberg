#include <RenderEngine/ImageOperatorSystem/Operators/BuiltInOperators.hpp>

namespace heisenberg::ImageOperatorSystem {
namespace {
class LogGrade final : public ImageOperator {
    OperatorDefinition desc_;

  public:
    LogGrade(std::string id, std::string label, std::string parameter, double maximum)
        : desc_{
              std::move(id),
              1,
              std::move(label),
              OperatorCategory::Color,
              {{"image"}, {"image", PortDirection::Output}},
              {{std::move(parameter), ParameterType::Number, 1.0, 0.0, maximum}},
              true
          } {}

    const OperatorDefinition& definition() const override {
        return desc_;
    }

    ImageRequirements requirements(const PreparedOperator&) const override {
        return {{{}}, {}, "ACEScct"};
    }

    bool isBypass(const ParameterValues& values) const override {
        return std::get<double>(values.begin()->second) == 1.0;
    }

    Images build(const PreparedOperator& frame, const ExpansionContext& c) const override {
        const float value = float(std::get<double>(frame.parameters.begin()->second));
        return {c.compute(
            desc_.displayName, frame.program, c.inputs, c.outputs.front(), std::as_bytes(std::span{&value, 1})
        )};
    }
};
} // namespace

void registerLogGrade(OperatorRegistry& registry) {
    registry.registerOperator(std::make_shared<LogGrade>("color.contrast", "Contrast", "contrast", 4.0));
    registry.registerOperator(
        std::make_shared<LogGrade>("color.saturation", "Saturation", "saturation", 2.0)
    );
}

} // namespace heisenberg::ImageOperatorSystem
