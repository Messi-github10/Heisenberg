#include "OcioProcessor.hpp"

namespace heisenberg::renderer::color {
struct ColorConfiguration::Impl {
    OCIO::ConstConfigRcPtr config;
    mutable std::mutex mutex;

    struct CachedProcessor {
        ColorProcessor processor;
        uint64_t used = 0;
    };

    mutable std::map<std::string, CachedProcessor> processors;
    mutable uint64_t clock = 0;

    void store(const std::string& key, const ColorProcessor& processor) const {
        if (processors.size() >= kProgramCacheCapacity) {
            auto oldest =
                std::min_element(processors.begin(), processors.end(), [](const auto& a, const auto& b) {
                    return a.second.used < b.second.used;
                });
            processors.erase(oldest);
        }

        processors.emplace(key, CachedProcessor{processor, ++clock});
    }

    explicit Impl(const std::string& id) {
        if (id != kConfigId) {
            throw std::invalid_argument("Unsupported color config ID: " + id);
        }

        // Deliberately independent of OCIO environment/current global config.
        config = OCIO::Config::CreateFromBuiltinConfig(id.c_str());
        config->validate();
    }
};

ColorConfiguration::ColorConfiguration(const std::string& id) : impl_(std::make_unique<Impl>(id)) {}

ColorConfiguration::~ColorConfiguration() = default;

ColorProcessor ColorConfiguration::processor(
    const std::string& source,
    const std::string& destination,
    double gain,
    const std::string& linearPrimaries
) const {
    std::lock_guard lock(impl_->mutex);
    const std::string key = "space\n" + source + "\n" + destination + "\n" +
                            std::to_string(std::bit_cast<uint64_t>(gain)) + "\n" + linearPrimaries;

    if (auto it = impl_->processors.find(key); it != impl_->processors.end()) {
        it->second.used = ++impl_->clock;
        return it->second.processor;
    }

    ColorProcessor result;
    result.impl_ = std::make_shared<ColorProcessor::Impl>();
    // The built-in studio config provides linear BT.2020, but no 2.4
    // display-referred BT.2020 input. Compose that decode without a view.
    const bool sdr2020 = source == "Rec.1886 Rec.2020 - Display";
    if (gain == 1.0 && !sdr2020 && linearPrimaries.empty()) {
        result.impl_->processor = impl_->config->getProcessor(source.c_str(), destination.c_str());
    } else {
        auto group = OCIO::GroupTransform::Create();
        auto space = OCIO::ColorSpaceTransform::Create();
        if (sdr2020) {
            auto decode = OCIO::ExponentTransform::Create();
            const double exponent[]{2.4, 2.4, 2.4, 1};
            decode->setValue(exponent);
            decode->setNegativeStyle(OCIO::NEGATIVE_MIRROR);
            group->appendTransform(decode);
        }
        if (!linearPrimaries.empty()) {
            // Separate the transfer from the primary conversion. The Rec.2100
            // display and its linear counterpart share the same RGB basis.
            if (source != "Rec.2100-PQ - Display" && source != "Rec.2100-HLG - Display") {
                throw std::invalid_argument("Independent primaries require a PQ or HLG input");
            }
            auto decode = OCIO::ColorSpaceTransform::Create();
            decode->setSrc(source.c_str());
            decode->setDst("Linear Rec.2020");
            group->appendTransform(decode);
        }
        space->setSrc(
            !linearPrimaries.empty() ? linearPrimaries.c_str()
            : sdr2020                ? "Linear Rec.2020"
                                     : source.c_str()
        );
        space->setDst(destination.c_str());
        group->appendTransform(space);
        auto scale = OCIO::MatrixTransform::Create();
        const double m[] = {gain, 0, 0, 0, 0, gain, 0, 0, 0, 0, gain, 0, 0, 0, 0, 1};
        scale->setMatrix(m);
        group->appendTransform(scale);
        result.impl_->processor = impl_->config->getProcessor(group);
    }
    result.impl_->cpu = result.impl_->processor->getDefaultCPUProcessor();

    impl_->store(key, result);
    return result;
}

ColorProcessor ColorConfiguration::lutProcessor(const std::string& filename) const {
    // File contents may change under the same path; do not cache by filename.
    auto transform = OCIO::FileTransform::Create();
    transform->setSrc(filename.c_str());
    transform->setInterpolation(OCIO::INTERP_TETRAHEDRAL);

    ColorProcessor result;
    result.impl_ = std::make_shared<ColorProcessor::Impl>();
    result.impl_->processor = impl_->config->getProcessor(transform);
    result.impl_->cpu = result.impl_->processor->getDefaultCPUProcessor();
    return result;
}

ColorProcessor ColorConfiguration::lutProcessor(
    uint32_t size,
    const std::vector<std::array<float, 3>>& samples,
    const std::array<float, 3>& domainMin,
    const std::array<float, 3>& domainMax
) const {
    if (size < 2 || size > 128 || samples.size() != size_t(size) * size * size) {
        throw std::invalid_argument("Invalid 3D LUT size or sample count");
    }

    auto group = OCIO::GroupTransform::Create();
    auto domain = OCIO::MatrixTransform::Create();
    double matrix[16] = {}, offset[4] = {};
    matrix[15] = 1.0;

    for (size_t c = 0; c < 3; ++c) {
        const double span = double(domainMax[c]) - domainMin[c];
        if (!std::isfinite(span) || span <= 0.0 || !std::isfinite(domainMin[c])) {
            throw std::invalid_argument("Invalid 3D LUT input domain");
        }
        matrix[c * 5] = 1.0 / span;
        offset[c] = -domainMin[c] / span;
    }

    domain->setMatrix(matrix);
    domain->setOffset(offset);
    group->appendTransform(domain);

    auto lut = OCIO::Lut3DTransform::Create(size);
    lut->setInterpolation(OCIO::INTERP_TETRAHEDRAL);

    for (uint32_t b = 0; b < size; ++b) {
        for (uint32_t g = 0; g < size; ++g) {
            for (uint32_t r = 0; r < size; ++r) {
                const auto& value = samples[(size_t(b) * size + g) * size + r];
                if (!std::all_of(value.begin(), value.end(), [](float v) { return std::isfinite(v); })) {
                    throw std::invalid_argument("Non-finite 3D LUT sample");
                }
                lut->setValue(r, g, b, value[0], value[1], value[2]);
            }
        }
    }

    group->appendTransform(lut);

    ColorProcessor result;
    result.impl_ = std::make_shared<ColorProcessor::Impl>();
    result.impl_->processor = impl_->config->getProcessor(group);
    result.impl_->cpu = result.impl_->processor->getDefaultCPUProcessor();
    return result;
}

ColorProcessor ColorConfiguration::displayProcessor(
    const std::string& source,
    const std::string& display,
    const std::string& view
) const {
    std::lock_guard lock(impl_->mutex);
    const std::string key = "display\n" + source + "\n" + display + "\n" + view;

    if (auto it = impl_->processors.find(key); it != impl_->processors.end()) {
        it->second.used = ++impl_->clock;
        return it->second.processor;
    }

    ColorProcessor result;
    result.impl_ = std::make_shared<ColorProcessor::Impl>();
    result.impl_->processor = impl_->config->getProcessor(
        source.c_str(), display.c_str(), view.c_str(), OCIO::TRANSFORM_DIR_FORWARD
    );
    result.impl_->cpu = result.impl_->processor->getDefaultCPUProcessor();

    impl_->store(key, result);
    return result;
}

std::string ColorConfiguration::canonicalSpace(const std::string& name) const {
    if (name == "Rec.1886 Rec.2020 - Display") {
        return name;
    }
    auto space = impl_->config->getColorSpace(name.c_str());
    if (!space) {
        throw std::invalid_argument("Unknown OCIO input override: " + name);
    }
    return space->getName();
}

bool ColorConfiguration::sceneReferred(const std::string& name) const {
    const auto space = impl_->config->getColorSpace(name.c_str());
    if (!space) {
        return false;
    }
    const std::string_view encoding(space->getEncoding());
    return encoding == "log" || encoding == "scene-linear" || name == "Camera Rec.709";
}

std::vector<std::string> ColorConfiguration::colorSpaces() const {
    std::vector<std::string> result;
    for (int i = 0; i < impl_->config->getNumColorSpaces(); ++i) {
        result.emplace_back(impl_->config->getColorSpaceNameByIndex(i));
    }
    return result;
}

} // namespace heisenberg::renderer::color
