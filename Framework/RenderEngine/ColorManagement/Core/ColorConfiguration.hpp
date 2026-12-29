#pragma once
#include "../Input/InputResolver.hpp"

namespace heisenberg::renderer::color {
class ColorProcessor {
  public:
    ColorProcessor();
    ~ColorProcessor();
    ColorProcessor(const ColorProcessor&);
    ColorProcessor& operator=(const ColorProcessor&);
    explicit operator bool() const;

    void applyRGBA(float* pixels, size_t pixelCount) const;
    GpuProgram gpuProgram() const;
    std::shared_ptr<const GpuProgram> gpuProgramSnapshot() const;

  private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    friend class ColorConfiguration;
};

class ColorConfiguration {
  public:
    explicit ColorConfiguration(const std::string& configId = kConfigId);
    ~ColorConfiguration();
    ColorConfiguration(const ColorConfiguration&) = delete;
    ColorConfiguration& operator=(const ColorConfiguration&) = delete;

    ColorInputResolve resolveInput(
        const VideoSpec& metadata,
        const std::string& overrideSpace = {},
        int inputPolicyVersion = 2
    ) const;
    ColorProcessor processor(
        const std::string& source,
        const std::string& destination,
        double gain = 1.0,
        const std::string& linearPrimaries = {}
    ) const;
    ColorProcessor lutProcessor(const std::string& filename) const;
    ColorProcessor lutProcessor(
        uint32_t size,
        const std::vector<std::array<float, 3>>& samples,
        const std::array<float, 3>& domainMin,
        const std::array<float, 3>& domainMax
    ) const;
    ColorProcessor displayProcessor(
        const std::string& source = kWorkingSpace,
        const std::string& display = kPreviewDisplay,
        const std::string& view = kOutputView
    ) const;
    std::vector<std::string> colorSpaces() const;
    bool sceneReferred(const std::string& name) const;

  private:
    std::string canonicalSpace(const std::string&) const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer::color
