#pragma once
#include "ITextureTransferFactory.hpp"

namespace heisenberg::renderer::interop {
class TextureTransferRegistry {
  public:
    static const ITextureTransferFactory* find(TextureApi source, TextureApi target);

    template <class Transfer = ITextureTransfer>
    static std::shared_ptr<Transfer>
    create(TextureApi source, TextureApi target, const TextureTransferDesc& desc) {
        auto* factory = find(source, target);
        if (!factory) {
            throw std::invalid_argument("Unsupported texture transfer direction");
        }
        auto result = factory->create(desc);
        if (!result) {
            return {};
        }
        auto typed = std::dynamic_pointer_cast<Transfer>(result);
        if (!typed) {
            throw std::invalid_argument("Unexpected texture transfer interface");
        }
        return typed;
    }
};
} // namespace heisenberg::renderer::interop
