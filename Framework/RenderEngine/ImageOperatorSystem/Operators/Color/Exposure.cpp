#include <RenderEngine/ImageOperatorSystem/Operators/BuiltInOperators.hpp>

namespace heisenberg::ImageOperatorSystem {
namespace {

struct Exposure final : ImageOperator {
    const OperatorDefinition& definition() const override {
        static const OperatorDefinition d{
            "color.exposure",
            1,
            "Exposure",
            OperatorCategory::Color,
            {{"image"}, {"image", PortDirection::Output}},
            {{"ev", ParameterType::Number, 0.0, -32.0, 32.0}},
            true
        };
        return d;
    }

    bool isBypass(const ParameterValues& values) const override {
        return std::get<double>(values.at("ev")) == 0.0;
    }

    ImageRequirements requirements(const PreparedOperator&) const override {
        return {{{}}, {}, "ACEScg"};
    }

    Images build(const PreparedOperator& frame, const ExpansionContext& c) const override {
        const float ev = float(std::get<double>(frame.parameters.at("ev")));
        return {c.compute(
            "Exposure", frame.program, c.inputs, c.outputs.front(), std::as_bytes(std::span{&ev, 1})
        )};
    }
};

} // namespace

void registerExposure(OperatorRegistry& registry) {
    registry.registerOperator(std::make_shared<Exposure>());
}

} // namespace heisenberg::ImageOperatorSystem
