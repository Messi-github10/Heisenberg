#include <RenderEngine/ImageOperatorSystem/Operators/BuiltInOperators.hpp>

#include <limits>

namespace heisenberg::ImageOperatorSystem {
namespace {

struct BlurConstants {
    int32_t dx, dy, radius;
    float sigma;
};

struct GaussianBlur final : ImageOperator {
    const OperatorDefinition& definition() const override {
        static const OperatorDefinition d{
            "filter.gaussian_blur",
            1,
            "Gaussian Blur",
            OperatorCategory::Filter,
            {{"image"}, {"image", PortDirection::Output}},
            {{"radius", ParameterType::Integer, int64_t(0), 0.0, 32.0},
             {"sigma", ParameterType::Number, 0.0, 0.0, std::numeric_limits<float>::max()}},
            true
        };
        return d;
    }

    bool isBypass(const ParameterValues& values) const override {
        return std::get<int64_t>(values.at("radius")) == 0;
    }

    ImageRequirements requirements(const PreparedOperator& frame) const override {
        const auto r = uint32_t(std::get<int64_t>(frame.parameters.at("radius")));
        return {{{}}, {r, r, r, r}, "ACEScg"};
    }

    Images build(const PreparedOperator& frame, const ExpansionContext& c) const override {
        const auto radius = int32_t(std::get<int64_t>(frame.parameters.at("radius")));
        const auto sigma = float(std::get<double>(frame.parameters.at("sigma")));
        const BlurConstants horizontal{1, 0, radius, sigma}, vertical{0, 1, radius, sigma};
        const auto& output = c.outputs.front();
        auto temp = c.compute(
            "GaussianBlur.Horizontal", frame.program, c.inputs, output,
            std::as_bytes(std::span{&horizontal, 1})
        );
        return {c.compute(
            "GaussianBlur.Vertical", frame.program, {temp}, output, std::as_bytes(std::span{&vertical, 1})
        )};
    }
};

} // namespace

void registerGaussianBlur(OperatorRegistry& registry) {
    registry.registerOperator(std::make_shared<GaussianBlur>());
}

} // namespace heisenberg::ImageOperatorSystem
