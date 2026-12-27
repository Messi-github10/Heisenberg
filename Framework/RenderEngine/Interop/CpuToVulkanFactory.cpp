#include "ITextureTransferFactory.hpp"
#include <RenderEngine/Backend/LibPlacebo/PlaneUploader.hpp>

namespace heisenberg::renderer::interop {

struct CpuToVulkanFactory final : TextureTransferFactory<TextureApi::Cpu, TextureApi::Vulkan, UploadDesc> {
    std::shared_ptr<ITextureTransfer> build(const UploadDesc& options) const override {
        if (!options.gpu) {
            throw std::invalid_argument("Missing upload GPU");
        }
        return std::make_shared<PlaneUploader>(options.gpu);
    }
};

const ITextureTransferFactory& cpuToVulkanFactory() {
    static const CpuToVulkanFactory factory;
    return factory;
}
} // namespace heisenberg::renderer::interop
