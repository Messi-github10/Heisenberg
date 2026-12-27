#include <RenderEngine/ImageOperatorSystem/Operators/BuiltInOperators.hpp>

namespace heisenberg::ImageOperatorSystem {
namespace {

struct NormalBlend final : ImageOperator {
    const OperatorDefinition& definition() const override {
        static const OperatorDefinition d{
            "blend.normal",
            1,
            "Normal Blend",
            OperatorCategory::Blend,
            {{"background"}, {"foreground"}, {"image", PortDirection::Output}},
            {{"opacity", ParameterType::Number, 1.0, 0.0, 1.0}}
        };
        return d;
    }

    ImageRequirements requirements(const PreparedOperator&) const override {
        return {{{}, {}}, {}, {}};
    }

    Images build(const PreparedOperator& frame, const ExpansionContext& c) const override {
        const float opacity = float(std::get<double>(frame.parameters.at("opacity")));
        return {c.compute(
            "Blend", frame.program, c.inputs, c.outputs.front(), std::as_bytes(std::span{&opacity, 1})
        )};
    }
};

} // namespace

void registerNormalBlend(OperatorRegistry& registry) {
    registry.registerOperator(std::make_shared<NormalBlend>());
}

} // namespace heisenberg::ImageOperatorSystem
