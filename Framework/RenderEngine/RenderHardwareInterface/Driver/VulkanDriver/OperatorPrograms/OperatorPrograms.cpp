#include <RenderEngine/RenderHardwareInterface/DriverApi/ProgramLibrary.hpp>

#include <stdexcept>
#include <span>

namespace heisenberg::RenderHardwareInterface {
namespace {
constexpr uint32_t copy16[] = {
#include "copy16.inc"
};
constexpr uint32_t copy32[] = {
#include "copy32.inc"
};
constexpr uint32_t contrast[] = {
#include "contrast.inc"
};
constexpr uint32_t saturation[] = {
#include "saturation.inc"
};
constexpr uint32_t compositeKernel[] = {
#include "compositeKernel.inc"
};
constexpr uint32_t clearKernel[] = {
#include "clearKernel.inc"
};
constexpr uint32_t maskKernel[] = {
#include "maskKernel.inc"
};
constexpr uint32_t resizeKernel[] = {
#include "resizeKernel.inc"
};
constexpr uint32_t exposure[] = {
#include "exposure.inc"
};
constexpr uint32_t blur[] = {
#include "blur.inc"
};
constexpr uint32_t blend[] = {
#include "blend.inc"
};
constexpr uint32_t interpolate[] = {
#include "interpolate.inc"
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
    {"image.copy16", copy16, 1, 0},
    {"image.copy32", copy32, 1, 0},
    {"color.contrast", contrast, 1, 4},
    {"color.saturation", saturation, 1, 4},
    {"blend.layer", compositeKernel, 2, 48},
    {"generator.black", clearKernel, 0, 0},
    {"mask.crop", maskKernel, 1, 24},
    {"transform.resize", resizeKernel, 1, 0},
    {"color.exposure", exposure, 1, 4},
    {"filter.gaussian_blur", blur, 1, 16},
    {"blend.normal", blend, 2, 4},
    {"temporal.interpolate", interpolate, 2, 4},
    {"temporal.denoise", denoise, 5, 0},
    {"temporal.denoise.preview", preview, 3, 0}
};
} // namespace

std::string_view operatorBackend() {
    return "Vulkan";
}

ProgramDescriptor imageOperatorProgram(std::string_view id) {
    for (const auto& kernel : kernels) {
        if (kernel.id != id) {
            continue;
        }
        ProgramDescriptor program;
        program.code.assign(kernel.code.begin(), kernel.code.end());
        program.localSize = {8, 8, 1};
        program.pushConstantBytes = kernel.bytes;
        for (uint32_t i = 0; i < kernel.inputs; ++i) {
            program.bindings.push_back({i, BindingType::SampledImage});
        }
        program.bindings.push_back({kernel.inputs, BindingType::StorageImage});
        validateOperatorProgram(program);
        return program;
    }
    throw std::invalid_argument("No image operator program: " + std::string(id));
}

} // namespace heisenberg::RenderHardwareInterface
