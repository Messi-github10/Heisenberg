#include "NativeSurface.hpp"
#include "FFmpegHardwareBridge.hpp"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}

namespace heisenberg::renderer::interop {
namespace {
using Microsoft::WRL::ComPtr;
struct AmfSlot final : Slot {
    ComPtr<ID3D11Texture2D> texture;
    HANDLE handle{};
    ~AmfSlot() override {
        if (handle) CloseHandle(handle);
    }
    void attach(AVFrame& frame, int) override {
        frame.data[0] = reinterpret_cast<uint8_t*>(texture.Get());
        frame.data[1] = nullptr; // single slice
    }
};
struct AmfBackend final : Backend {
    ComPtr<ID3D11Device> device;
    std::shared_ptr<VulkanContext> vk;
    uint64_t adapter{};
    uint32_t width{};
    std::shared_ptr<Slot> create(uint32_t pitch, uint32_t height) override {
        auto slot = std::make_shared<AmfSlot>();
        slot->allocate(vk, adapter, uint64_t(pitch) * height * 3 / 2, false);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_NV12;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        ComPtr<IDXGIResource1> shared;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &slot->texture)) ||
            FAILED(slot->texture.As(&shared)) ||
            FAILED(shared->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                              nullptr, &slot->handle)))
            throw std::runtime_error("Cannot share AMF NV12 texture");
        constexpr auto type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkMemoryWin32HandlePropertiesKHR props{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        auto properties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            vkGetDeviceProcAddr(slot->device, "vkGetMemoryWin32HandlePropertiesKHR"));
        if (!properties) throw std::runtime_error("Vulkan NT import unavailable");
        check(properties(slot->device, type, slot->handle, &props), "AMF NT handle");
        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external.handleTypes = type;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
        info.extent = {width, height, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        check(vkCreateImage(slot->device, &info, nullptr, &slot->image), "Create AMF Vulkan image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(slot->device, slot->image, &req);
        req.memoryTypeBits &= props.memoryTypeBits;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = slot->image;
        VkImportMemoryWin32HandleInfoKHR importInfo{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated};
        importInfo.handleType = type;
        importInfo.handle = slot->handle;
        slot->imageMemory.allocate(vk->physicalDevice(), adapter, req, &importInfo);
        check(vkBindImageMemory(slot->device, slot->image, slot->imageMemory.handle, 0), "Bind AMF Vulkan image");
        return slot;
    }
};
}
std::unique_ptr<Backend> openAmf(AVCodecContext& codec, std::shared_ptr<VulkanContext> vk, uint64_t adapter) {
    auto lease = resource::applicationResources().acquire(adapter, resource::Api::D3D11, {"AMF adapter"});
    if (!lease) throw std::runtime_error("AMF sharing unavailable");
    codec.hw_device_ctx = video_device::wrap(lease.value, false);
    if (!codec.hw_device_ctx) throw std::runtime_error("AMF adapter selection failed");
    auto* hw = reinterpret_cast<AVHWDeviceContext*>(codec.hw_device_ctx->data);
    auto backend = std::make_unique<AmfBackend>();
    backend->device = static_cast<AVD3D11VADeviceContext*>(hw->hwctx)->device;
    backend->vk = vk;
    backend->adapter = adapter;
    backend->width = codec.width;
    codec.pix_fmt = AV_PIX_FMT_D3D11;
    return backend;
}
}
