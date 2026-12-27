#include <RenderEngine/ImageOperatorSystem/Operators/BuiltInOperators.hpp>

namespace heisenberg::ImageOperatorSystem {
namespace {

struct TemporalDenoise final : ImageOperator {
    const OperatorDefinition& definition() const override {
        static const OperatorDefinition d{
            "temporal.denoise",
            1,
            "Temporal Denoise",
            OperatorCategory::Temporal,
            {{"frames"}, {"image", PortDirection::Output}},
            {}
        };
        return d;
    }

    std::string program(const ParameterValues&, PreparationContext context) const override {
        return context.quality == Quality::Preview ? "temporal.denoise.preview" : "temporal.denoise";
    }

    ImageRequirements requirements(const PreparedOperator& frame) const override {
        const int radius = frame.quality == Quality::Preview ? 1 : 2;
        return {{{-radius, radius, 0}}, {}, {}, CachePolicy::TemporalWindow};
    }

    Images build(const PreparedOperator& frame, const ExpansionContext& c) const override {
        return {c.compute("TemporalDenoise", frame.program, c.inputs, c.outputs.front())};
    }
};

} // namespace

void registerTemporalDenoise(OperatorRegistry& registry) {
    registry.registerOperator(std::make_shared<TemporalDenoise>());
}

} // namespace heisenberg::ImageOperatorSystem
