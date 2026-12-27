#pragma once

#include "EffectGraph.hpp"

#include <filesystem>
#include <array>

namespace heisenberg::effects {

enum class ImageBinding { Storage, Linear, Nearest };

struct EffectField {
    std::string name;
    uint32_t offset;
    EffectParameterValue initial;
    bool exposed;
    double minimum, maximum;
};

struct EffectDefinition {
    std::string id, name;
    uint64_t revision = 0;
    std::filesystem::path binary;
    std::vector<ImageBinding> inputs, extras;
    int32_t outputs = 0;
    std::vector<EffectField> fields;
    std::vector<std::array<int32_t, 2>> directions;
    uint32_t uniformSize = 0, width = 0, height = 0;
    bool resize = false, identityLut = false, clear = false;
    uint32_t readbackSize = 0, readbackSlot = 0;
    std::string resources;
    EffectParameter defaults() const;
    bool accepts(const EffectParameter&) const;
    std::vector<std::byte> pack(const EffectParameter&, std::array<int32_t, 2>) const;
};

class EffectManifest {
  public:
    explicit EffectManifest(const std::filesystem::path&);
    std::shared_ptr<const EffectDefinition> find(const std::string&) const;

    const auto& definitions() const {
        return entries_;
    }

    static std::filesystem::path installed();

  private:
    std::unordered_map<std::string, std::shared_ptr<const EffectDefinition>> entries_;
};

} // namespace heisenberg::effects
