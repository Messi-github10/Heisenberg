#include <RenderEngine/RenderHardwareInterface/DriverApi/ProgramLibrary.hpp>

#include <spirv_cross/spirv_cross.hpp>
#include <nlohmann/json.hpp>

#include <fstream>
#include <map>

namespace heisenberg::RenderHardwareInterface {
namespace {
using Json = nlohmann::json;
using namespace spirv_cross;

void check(bool ok, const std::string& reason) {
    if (!ok) {
        throw std::invalid_argument("Compute shader contract: " + reason);
    }
}

Groups reflect(const ProgramDescriptor& program, uint32_t uniformSize, const Json& manifest) {
    Compiler c(program.code);
    c.set_entry_point(program.entry, spv::ExecutionModelGLCompute);
    auto resources = c.get_shader_resources();
    std::map<uint32_t, BindingType> expected;
    for (auto b : program.bindings) {
        check(expected.emplace(b.slot, b.type).second, "duplicate binding");
    }
    std::map<uint32_t, Json> declared;
    if (!manifest.is_null()) {
        check(manifest.is_array() && manifest.size() == expected.size(), "resource count");
        for (auto& item : manifest) {
            check(
                item.value("set", 0) == 0 &&
                    declared.emplace(item.at("binding").get<uint32_t>(), item).second,
                "invalid resource declaration"
            );
        }
    }
    auto verify = [&](const auto& list, BindingType type, const char* kind) {
        for (const auto& res : list) {
            auto slot = c.get_decoration(res.id, spv::DecorationBinding);
            check(
                c.get_decoration(res.id, spv::DecorationDescriptorSet) == 0 &&
                    c.get_type(res.type_id).array.empty() && expected.contains(slot) &&
                    expected.at(slot) == type,
                "binding " + std::to_string(slot)
            );
            expected.erase(slot);
            const auto& base = c.get_type(res.base_type_id);
            if (type == BindingType::UniformBuffer) {
                check(c.get_declared_struct_size(base) <= uniformSize, "uniform overflow");
            }
            if (type == BindingType::StorageImage) {
                check(
                    base.image.format == spv::ImageFormatRgba16f ||
                        base.image.format == spv::ImageFormatRgba32f,
                    "storage image format"
                );
            }
            if (manifest.is_null()) {
                continue;
            }
            const auto& d = declared.at(slot);
            check(
                d.at("kind") == kind && (!d.contains("name") || d.at("name") == res.name),
                "resource type/name " + res.name
            );
            if (type == BindingType::StorageImage) {
                const auto access = c.has_decoration(res.id, spv::DecorationNonWritable)   ? "read"
                                    : c.has_decoration(res.id, spv::DecorationNonReadable) ? "write"
                                                                                           : "readwrite";
                auto format = base.image.format == spv::ImageFormatRgba16f ? "rgba16f" : "rgba32f";
                check(
                    d.value("access", access) == access && d.value("format", format) == format,
                    "image access/format"
                );
            }
            if (type == BindingType::UniformBuffer) {
                const auto size = c.get_declared_struct_size(base);
                check(
                    d.value("block_size", size) == size && d.value("cpp_size", uniformSize) == uniformSize,
                    "block size"
                );
                if (d.contains("members")) {
                    for (const auto& [name, offset] : d.at("members").items()) {
                        bool matches = false;
                        for (uint32_t i = 0; i < base.member_types.size(); ++i) {
                            if (c.get_member_name(res.base_type_id, i) == name) {
                                matches = c.type_struct_member_offset(base, i) == offset;
                            }
                        }
                        check(matches, "member offset " + name);
                    }
                }
            }
        }
    };
    verify(resources.storage_images, BindingType::StorageImage, "storage_image");
    verify(resources.separate_images, BindingType::SampledImage, "separate_image");
    verify(resources.sampled_images, BindingType::CombinedSampler, "sampled_image");
    verify(resources.uniform_buffers, BindingType::UniformBuffer, "ubo");
    verify(resources.storage_buffers, BindingType::StorageBuffer, "ssbo");
    check(
        expected.empty() && resources.separate_samplers.empty() && resources.subpass_inputs.empty(),
        "missing or extra descriptors"
    );
    check(
        resources.push_constant_buffers.size() == (program.pushConstantBytes ? 1u : 0u), "push constant count"
    );
    if (program.pushConstantBytes) {
        const auto& block = c.get_type(resources.push_constant_buffers.front().base_type_id);
        check(c.get_declared_struct_size(block) == program.pushConstantBytes, "push constant size");
        uint32_t offset = 0;
        for (uint32_t i = 0; i < block.member_types.size(); ++i) {
            check(c.type_struct_member_offset(block, i) == offset, "push constant layout");
            offset += uint32_t(c.get_declared_struct_member_size(block, i));
        }
    }
    Groups groups{
        c.get_execution_mode_argument(spv::ExecutionModeLocalSize, 0),
        c.get_execution_mode_argument(spv::ExecutionModeLocalSize, 1),
        c.get_execution_mode_argument(spv::ExecutionModeLocalSize, 2)
    };
    check(groups.x && groups.y && groups.z == 1, "invalid 2D local size");
    return groups;
}
} // namespace

void validateOperatorProgram(const ProgramDescriptor& program) {
    auto groups = reflect(program, 0, nullptr);
    check(
        groups.x == program.localSize.x && groups.y == program.localSize.y && groups.z == program.localSize.z,
        "local size mismatch"
    );
}

ProgramDescriptor manifestProgram(
    const std::filesystem::path& path,
    std::vector<Binding> bindings,
    uint32_t uniformSize,
    std::string_view resources
) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff bytes = file.tellg();
    check(bytes >= 20 && bytes % 4 == 0 && bytes <= 64 * 1024 * 1024, "invalid or missing shader binary");
    ProgramDescriptor program;
    program.code.resize(size_t(bytes) / 4);
    file.seekg(0);
    check(bool(file.read(reinterpret_cast<char*>(program.code.data()), bytes)), "incomplete shader binary");
    program.bindings = std::move(bindings);
    program.localSize =
        reflect(program, uniformSize, resources.empty() ? Json(nullptr) : Json::parse(resources));
    return program;
}
} // namespace heisenberg::RenderHardwareInterface
