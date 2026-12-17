#include "OperatorPrograms.hpp"
#include <stdexcept>
#include <span>

namespace heisenberg::RenderHardwareInterface {
namespace {
constexpr uint32_t exposure[] = {
#include "exposure.inc"
};
constexpr uint32_t blur[] = {
#include "blur.inc"
};
constexpr uint32_t blend[] = {
#include "blend.inc"
};
constexpr uint32_t denoise[] = {
#include "denoise.inc"
};
constexpr uint32_t preview[] = {
#include "preview.inc"
};

struct Kernel {
    std::string_view id;
    std::span<const uint32_t> code;
    uint32_t inputs, bytes;
};
constexpr Kernel kernels[] = {
    {"color.exposure", exposure, 1, 4},
    {"filter.gaussian_blur", blur, 1, 16},
    {"blend.normal", blend, 2, 4},
    {"temporal.denoise", denoise, 5, 0},
    {"temporal.denoise.preview", preview, 3, 0}
};
}

ProgramDescriptor imageOperatorProgram(std::string_view id) {
    for (const auto& kernel : kernels) {
        if (kernel.id != id) continue;
        ProgramDescriptor program;
        program.code.assign(kernel.code.begin(), kernel.code.end());
        program.localSize = {8, 8, 1};
        program.pushConstantBytes = kernel.bytes;
        for (uint32_t i = 0; i < kernel.inputs; ++i)
            program.bindings.push_back({i, BindingType::SampledImage});
        program.bindings.push_back({kernel.inputs, BindingType::StorageImage});
        return program;
    }
    throw std::invalid_argument("No image operator program: " + std::string(id));
}

} // namespace heisenberg::RenderHardwareInterface
