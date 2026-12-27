#pragma once
#include "ITextureTransfer.hpp"
#include "TextureTransferDesc.hpp"
#include <stdexcept>

namespace heisenberg::renderer::interop {
struct ITextureTransferFactory {
    virtual ~ITextureTransferFactory() = default;
    virtual TextureApi sourceApi() const = 0;
    virtual TextureApi targetApi() const = 0;
    virtual std::shared_ptr<ITextureTransfer> create(const TextureTransferDesc&) const = 0;
};

template <TextureApi From, TextureApi To, typename Desc>
struct TextureTransferFactory : ITextureTransferFactory {
    TextureApi sourceApi() const final {
        return From;
    }

    TextureApi targetApi() const final {
        return To;
    }

    std::shared_ptr<ITextureTransfer> create(const TextureTransferDesc& desc) const final {
        auto* options = std::get_if<Desc>(&desc);
        if (!options) {
            throw std::invalid_argument("Descriptor does not match texture transfer direction");
        }
        return build(*options);
    }

    virtual std::shared_ptr<ITextureTransfer> build(const Desc&) const = 0;
};

const ITextureTransferFactory& cpuToVulkanFactory();
const ITextureTransferFactory& vulkanToCpuFactory();
const ITextureTransferFactory& d3d11ToVulkanFactory();
const ITextureTransferFactory& vulkanToCudaFactory();
const ITextureTransferFactory& vulkanToAmfFactory();
} // namespace heisenberg::renderer::interop
