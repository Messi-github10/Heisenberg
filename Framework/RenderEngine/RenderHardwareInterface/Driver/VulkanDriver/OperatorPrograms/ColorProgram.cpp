#include <RenderEngine/RenderHardwareInterface/DriverApi/ProgramLibrary.hpp>
#include <Common/GpuProgram.hpp>

#include <shaderc/shaderc.h>

#include <cstring>
#include <map>
#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {
namespace {
std::vector<uint32_t> compile(const std::string& source) {
    auto compiler = shaderc_compiler_initialize();
    auto options = shaderc_compile_options_initialize();
    if (!compiler || !options) {
        if (options) {
            shaderc_compile_options_release(options);
        }
        if (compiler) {
            shaderc_compiler_release(compiler);
        }
        throw std::runtime_error("Could not initialize shaderc");
    }
    shaderc_compile_options_set_target_env(
        options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2
    );
    shaderc_compile_options_set_target_spirv(options, shaderc_spirv_version_1_5);
    auto result = shaderc_compile_into_spv(
        compiler, source.data(), source.size(), shaderc_compute_shader, "ColorGpuPass.comp", "main", options
    );
    std::vector<uint32_t> binary;
    std::string error;
    if (!result) {
        error = "shaderc returned no result";
    } else if (shaderc_result_get_compilation_status(result) != shaderc_compilation_status_success) {
        error = shaderc_result_get_error_message(result);
    } else {
        binary.resize(shaderc_result_get_length(result) / sizeof(uint32_t));
        std::memcpy(binary.data(), shaderc_result_get_bytes(result), binary.size() * sizeof(uint32_t));
    }
    if (result) {
        shaderc_result_release(result);
    }
    shaderc_compile_options_release(options);
    shaderc_compiler_release(compiler);
    if (!error.empty()) {
        throw std::runtime_error("OCIO Vulkan shader compile failed: " + error);
    }
    return binary;
}

// Shader producers reserve set 0 for pixels and set 1 for constants and LUTs.
// Resolve decorations in the backend, independent of GLSL spelling or order.
void flattenBindings(std::vector<uint32_t>& words) {
    constexpr uint32_t decorate = 71, binding = 33, descriptorSet = 34;
    std::map<uint32_t, uint32_t*> slots;
    std::vector<uint32_t> auxiliary;
    for (size_t i = 5; i < words.size();) {
        const auto length = words[i] >> 16;
        if (!length || length > words.size() - i) {
            throw std::runtime_error("Malformed shader instruction");
        }
        if ((words[i] & 0xffff) == decorate && length == 4) {
            if (words[i + 2] == binding) {
                slots[words[i + 1]] = &words[i + 3];
            }
            if (words[i + 2] == descriptorSet && words[i + 3] == 1) {
                auxiliary.push_back(words[i + 1]);
                words[i + 3] = 0;
            }
        }
        i += length;
    }
    for (auto id : auxiliary) {
        *slots.at(id) += 2;
    }
}
} // namespace

ProgramDescriptor colorProgram(const effects::GpuProgram& program, Format output) {
    if (program.functionName.empty() || program.shaderText.empty() || program.cacheId.empty()) {
        throw std::invalid_argument("Invalid color program");
    }
    if (output != Format::RGBA16F && output != Format::RGBA32F) {
        throw std::invalid_argument("Color output must be floating-point RGBA");
    }
    std::string source = R"glsl(#version 460
layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=0) uniform sampler2D colorInput;
layout(set=0,binding=1,rgba16f) writeonly uniform image2D colorOutput;
)glsl";
    if (output == Format::RGBA32F) {
        source.replace(source.find("rgba16f"), 7, "rgba32f");
    }
    source += program.shaderText;
    source +=
        "\nvoid main(){ivec2 p=ivec2(gl_GlobalInvocationID.xy);if(any(greaterThanEqual(p,imageSize(colorOutput))))return;"
        "vec4 c=texelFetch(colorInput,p,0);vec4 r=" +
        program.functionName + "(c);r.a=c.a;imageStore(colorOutput,p,r);}";
    ProgramDescriptor result;
    result.localSize = {8, 8, 1};
    result.bindings = {{0, BindingType::CombinedSampler}, {1, BindingType::StorageImage}};
    if (!program.uniformData.empty()) {
        result.bindings.push_back({2, BindingType::UniformBuffer});
    }
    for (const auto& lut : program.textures()) {
        if (!lut.binding || lut.binding > UINT32_MAX - 2) {
            throw std::invalid_argument("Invalid LUT binding");
        }
        result.bindings.push_back({lut.binding + 2, BindingType::CombinedSampler});
    }
    result.code = compile(source);
    flattenBindings(result.code);
    return result;
}

} // namespace heisenberg::RenderHardwareInterface
