#pragma once
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>
#include <libplacebo/gpu.h>
#include <memory>
#include <variant>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace heisenberg::renderer {
class VulkanContext;

namespace interop {
enum class TextureApi { Cpu, Vulkan, D3D11, Cuda, Amf };

struct UploadDesc {
    pl_gpu gpu{};
};

struct DownloadDesc {
    size_t slots = 1;
};

struct D3D11ImportDesc {
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    vulkan::VulkanImageContext vk;
    int width{}, height{};
};

struct VulkanExportDesc {
    std::shared_ptr<VulkanContext> vk;
    uint64_t adapterLuid() const;
};

using TextureTransferDesc = std::variant<UploadDesc, DownloadDesc, D3D11ImportDesc, VulkanExportDesc>;
} // namespace interop
} // namespace heisenberg::renderer
