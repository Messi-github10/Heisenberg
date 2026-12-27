#include "EffectManifest.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <atomic>
#include <cstring>
#include <fstream>
#include <unordered_set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace heisenberg::effects {
namespace {
using Json = nlohmann::json;

void check(bool valid, const std::string& message) {
    if (!valid) {
        throw std::invalid_argument("Effect manifest: " + message);
    }
}

int32_t integer(const Json& value, int32_t minimum = 0) {
    const double n = value.get<double>();
    check(std::isfinite(n) && n >= minimum && n <= INT32_MAX && n == std::floor(n), "invalid integer");
    return int32_t(n);
}

ImageBinding binding(const std::string& type) {
    if (type == "sampled_linear") {
        return ImageBinding::Linear;
    }
    if (type == "sampled_nearest") {
        return ImageBinding::Nearest;
    }
    check(type == "storage" || type == "storage_image", "unknown input binding " + type);
    return ImageBinding::Storage;
}

EffectField field(const Json& p, uint32_t size) {
    EffectField f;
    f.name = p.at("name").get<std::string>();
    f.offset = integer(p.at("offset"));
    f.exposed = p.value("exposed", true);
    check(!f.name.empty() && f.offset % 4 == 0 && f.offset + 4 <= size, "invalid uniform field");
    const auto type = p.at("type");
    const auto value = p.value("default", Json(0));
    if (type == "int") {
        f.initial = integer(value, INT32_MIN);
    } else if (type == "bool") {
        f.initial = value.is_boolean() ? value.get<bool>() : integer(value) != 0;
    } else {
        check(type == "float", "unknown field type");
        f.initial = value.get<float>();
    }
    f.minimum = p.value("min", -std::numeric_limits<double>::max());
    f.maximum = p.value("max", std::numeric_limits<double>::max());
    const double n = std::visit([](auto x) { return double(x); }, f.initial);
    check(std::isfinite(n) && n >= f.minimum && n <= f.maximum, "invalid default for " + f.name);
    return f;
}
} // namespace

std::filesystem::path EffectManifest::installed() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size >= path.size()) {
        return {};
    }
    path.resize(size);
    return std::filesystem::path(path).parent_path() / "resources/shaders/shader_manifest.json";
#else
    return "resources/shaders/shader_manifest.json";
#endif
}

EffectManifest::EffectManifest(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    check(bool(file), "cannot open library");
    const auto root = Json::parse(file);
    const auto& shaders = root.at("shaders");
    check(root.value("version", 1) == 1 && shaders.is_array() && !shaders.empty(), "invalid v1 library");
    for (const auto& s : shaders) {
        static std::atomic<uint64_t> next{1};
        auto d = std::make_shared<EffectDefinition>();
        d->revision = next.fetch_add(1);
        d->id = s.value("id", s.value("node", ""));
        d->name = s.value("name", d->id);
        check(
            !d->id.empty() && d->id != "input" && d->id != "output" && d->id != "program" &&
                !entries_.contains(d->id),
            "empty, reserved or duplicate id"
        );
        const auto kind = s.value("kind", "compute");
        check(kind == "compute" || kind == "multi_pass" || kind == "readback", "unsupported kind " + kind);
        const auto relative = std::filesystem::u8path(s.at("spirv").get<std::string>());
        check(!relative.empty() && !relative.has_root_path(), "expected relative binary name");
        for (const auto& part : relative) {
            check(part != "..", "binary outside library");
        }
        d->binary = std::filesystem::absolute(path).parent_path() / relative;
        auto count = integer(s.at("inputs"), 1);
        d->outputs = integer(s.at("outputs"), 1);
        check(count <= 128 && d->outputs <= 128, "too many image ports");
        for (const auto& b : s.value("input_bindings", Json::array())) {
            d->inputs.push_back(binding(b.get<std::string>()));
        }
        check(d->inputs.size() <= size_t(count), "too many bindings");
        d->inputs.resize(count, ImageBinding::Storage);
        for (const auto& b : s.value("extra_inputs", Json::array())) {
            check(!b.at("name").get<std::string>().empty(), "unnamed extra input");
            d->extras.push_back(binding(b.value("binding_type", "sampled_linear")));
        }
        d->width = integer(s.value("auxiliary_width", Json(0)));
        d->height = integer(s.value("auxiliary_height", Json(0)));
        d->identityLut = s.value("auxiliary_source", "") == "identity_lut";
        check(
            !d->identityLut || (d->width == 512 && d->height == 512 && !d->extras.empty()),
            "invalid identity LUT"
        );
        d->resize = s.value("output_size", "") == "parameters";
        d->uniformSize = integer(s.value("uniform_size", Json(0)));
        check(d->uniformSize <= 65536, "uniform block too large");
        std::unordered_set<uint32_t> offsets;
        std::unordered_set<std::string> names;
        for (const auto& p : s.value("parameters", Json::array())) {
            auto f = field(p, d->uniformSize);
            check(offsets.insert(f.offset).second && names.insert(f.name).second, "duplicate uniform");
            d->fields.push_back(std::move(f));
        }
        if (kind == "multi_pass") {
            check(count == 1 && d->outputs == 1, "multi-pass requires unary ports");
            for (const auto& p : s.at("passes")) {
                const auto& direction = p.at("direction");
                check(!p.at("name").get<std::string>().empty() && direction.size() == 2, "invalid pass");
                d->directions.push_back(
                    {integer(direction.at(0), INT32_MIN), integer(direction.at(1), INT32_MIN)}
                );
            }
            check(!d->directions.empty(), "missing passes");
        } else {
            d->directions.push_back({0, 0});
        }
        if (kind == "readback") {
            const auto& b = s.at("readback");
            d->readbackSize = integer(b.at("size"), 1);
            d->readbackSlot = integer(b.at("binding"), count);
            d->clear = b.value("clear", false);
            check(
                d->outputs == count && d->extras.empty() && !d->uniformSize &&
                    s.value("output", "passthrough") == "passthrough",
                "invalid readback ports"
            );
        }
        if (s.contains("resources")) {
            d->resources = s.at("resources").dump();
        }
        entries_.emplace(d->id, d);
    }
}

std::shared_ptr<const EffectDefinition> EffectManifest::find(const std::string& id) const {
    auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : it->second;
}

EffectParameter EffectDefinition::defaults() const {
    EffectParameter result;
    for (const auto& f : fields) {
        if (f.exposed) {
            result.emplace(f.name, f.initial);
        }
    }
    return result;
}

bool EffectDefinition::accepts(const EffectParameter& values) const {
    size_t count = 0;
    for (const auto& f : fields) {
        if (f.exposed) {
            auto it = values.find(f.name);
            if (it == values.end() || it->second.index() != f.initial.index()) {
                return false;
            }
            auto n = std::visit([](auto x) { return double(x); }, it->second);
            if (!std::isfinite(n) || n < f.minimum || n > f.maximum) {
                return false;
            }
            ++count;
        }
    }
    return count == values.size();
}

std::vector<std::byte>
EffectDefinition::pack(const EffectParameter& values, std::array<int32_t, 2> direction) const {
    if (!accepts(values)) {
        throw std::invalid_argument("Invalid parameters for " + id);
    }
    std::vector<std::byte> data(uniformSize);
    for (const auto& f : fields) {
        auto v = f.exposed ? values.at(f.name) : f.initial;
        if (!f.exposed && f.name == "directionX") {
            v = direction[0];
        }
        if (!f.exposed && f.name == "directionY") {
            v = direction[1];
        }
        std::visit(
            [&](auto n) {
                if constexpr (std::is_same_v<decltype(n), bool>) {
                    uint32_t bit = n;
                    std::memcpy(data.data() + f.offset, &bit, 4);
                } else {
                    std::memcpy(data.data() + f.offset, &n, 4);
                }
            },
            v
        );
    }
    return data;
}

} // namespace heisenberg::effects
