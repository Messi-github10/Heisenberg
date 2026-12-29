#include "ITextureTransferFactory.hpp"
#include "FFmpegHardwareBridge.hpp"

#include <Resources/Runtime/Vulkan/AmfVulkanDevice.hpp>

#include <AMF/core/Factory.h>
#include <AMF/core/VulkanAMF.h>
#include <AMF/core/Trace.h>
#include <AMF/core/Debug.h>

#include <vector>

// FFmpeg's C header refers to the SDK types without the C++ namespace.
using amf::AMFContext;
using amf::AMFFactory;
using amf::AMF_MEMORY_TYPE;
using amf::AMF_SURFACE_FORMAT;
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_amf.h>
}

namespace heisenberg::renderer::interop {
namespace {
constexpr auto handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr auto nv12 = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;

void checkAmf(AMF_RESULT status, const char* operation) {
    if (status != AMF_OK) {
        throw std::runtime_error(std::string(operation) + " (AMF " + std::to_string(status) + ")");
    }
}

// AMF owns its queue submissions. Give it a separate logical device on the
// render adapter so it can use its required extensions without racing rendering.
struct AmfDevice {
    std::shared_ptr<VulkanContext> owner;
    std::shared_ptr<VkDevice_T> logical;
    amf::AMFVulkanDevice native{sizeof(amf::AMFVulkanDevice)};
    PFN_vkGetMemoryWin32HandleKHR exportMemory{};
    AVBufferRef* ref{};
    amf::AMFContext1Ptr context;

    ~AmfDevice() {
        context = nullptr;
        av_buffer_unref(&ref);
    }

    void init(std::shared_ptr<VulkanContext> vk) {
        owner = std::move(vk);
        if (av_hwdevice_ctx_create(&ref, AV_HWDEVICE_TYPE_AMF, nullptr, nullptr, 0) < 0) {
            throw std::runtime_error("FFmpeg AMF device unavailable");
        }
        auto* hw = reinterpret_cast<AVHWDeviceContext*>(ref->data);
        auto* amfDevice = static_cast<AVAMFDeviceContext*>(hw->hwctx);
        // FFmpeg initializes DX11 on Windows. Leaving it active alongside Vulkan
        // causes the runtime to interpret the incoming surface on the wrong device.
        checkAmf(amfDevice->context->Terminate(), "Reset FFmpeg default AMF device");
        context = amf::AMFContext1Ptr(amfDevice->context);
        if (!context) {
            throw std::runtime_error("AMF Vulkan context unavailable");
        }

        amf_size count{};
        checkAmf(context->GetVulkanDeviceExtensions(&count, nullptr), "Query AMF Vulkan extensions");
        std::vector<const char*> extensions(count);
        checkAmf(context->GetVulkanDeviceExtensions(&count, extensions.data()), "Get AMF Vulkan extensions");

        native.hInstance = owner->vkInstance();
        native.hPhysicalDevice = owner->physicalDevice();
        logical = resource::borrowAmfVulkanDevice(owner, extensions);
        native.hDevice = logical.get();
        exportMemory = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
            vkGetDeviceProcAddr(native.hDevice, "vkGetMemoryWin32HandleKHR")
        );
        if (!exportMemory) {
            throw std::runtime_error("AMF Vulkan NT export unavailable");
        }
        checkAmf(context->InitVulkan(&native), "Initialize AMF Vulkan device");
    }
};

struct AmfSlot final : SharedTexture {
    std::shared_ptr<AmfDevice> amfDevice;
    amf::AMFSurfacePtr surface;
    amf::AMFVulkanSurface* native{};

    bool needsAcquireWait() const override {
        return native->Sync.bSubmitted;
    }

    void recordCopy(
        VkCommandBuffer cmd,
        const vulkan::VulkanImageRef& y,
        const vulkan::VulkanImageRef& uv,
        uint32_t width,
        uint32_t height
    ) override {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = owner->graphicsQueueFamily();
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
            1, &barrier
        );

        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1};
        region.extent = {width, height, 1};
        vkCmdCopyImage(cmd, y.image, y.layout, image, barrier.newLayout, 1, &region);

        region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT;
        region.extent = {width / 2, height / 2, 1};
        vkCmdCopyImage(cmd, uv.image, uv.layout, image, barrier.newLayout, 1, &region);

        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = owner->graphicsQueueFamily();
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
            nullptr, 1, &barrier
        );
    }

    NativeTextureView nativeView() override {
        native->Sync.bSubmitted = true;
        native->eCurrentLayout = VK_IMAGE_LAYOUT_GENERAL;
        return {reinterpret_cast<uint8_t*>(static_cast<amf::AMFSurface*>(surface)), nullptr, 0, 1};
    }

    void shareSemaphore() {
        auto get = reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(
            vkGetDeviceProcAddr(amfDevice->native.hDevice, "vkGetSemaphoreWin32HandleKHR")
        );
        auto import = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(
            vkGetDeviceProcAddr(device, "vkImportSemaphoreWin32HandleKHR")
        );
        if (!get || !import || !native->Sync.hSemaphore || native->Sync.pNext) {
            throw std::runtime_error("AMF binary semaphore sharing unavailable");
        }

        VkSemaphoreGetWin32HandleInfoKHR request{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
        request.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        request.semaphore = native->Sync.hSemaphore;
        HANDLE handle{};
        check(get(amfDevice->native.hDevice, &request, &handle), "Export AMF semaphore");
        std::unique_ptr<void, decltype(&CloseHandle)> close(handle, CloseHandle);

        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device, &info, nullptr, &sharedReady), "Create render semaphore");
        VkImportSemaphoreWin32HandleInfoKHR bind{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
        bind.semaphore = sharedReady;
        bind.handleType = request.handleType;
        bind.handle = handle;
        check(import(device, &bind), "Import AMF semaphore");
    }

    void share(uint64_t adapter, uint32_t width, uint32_t height, bool p010) {
        const auto format = p010 ? VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16 : nv12;
        const auto amfFormat = p010 ? amf::AMF_SURFACE_P010 : amf::AMF_SURFACE_NV12;
        checkAmf(
            amfDevice->context->AllocSurface(amf::AMF_MEMORY_VULKAN, amfFormat, width, height, &surface),
            "Allocate AMF 4:2:0"
        );
        if (!surface || surface->GetMemoryType() != amf::AMF_MEMORY_VULKAN ||
            surface->GetFormat() != amfFormat || surface->GetPlanesCount() != 2) {
            throw std::runtime_error("AMF did not allocate a Vulkan 4:2:0 surface");
        }
        auto* plane = surface->GetPlaneAt(0);
        auto* view = plane ? static_cast<amf::AMFVulkanView*>(plane->GetNative()) : nullptr;
        if (!view || view->cbSizeof < sizeof(*view) || !view->pSurface) {
            throw std::runtime_error("Missing AMF Vulkan plane");
        }
        native = view->pSurface;
        if (native->cbSizeof < sizeof(*native) || !native->hMemory || native->eFormat != format ||
            native->iWidth != width || native->iHeight != height ||
            !(native->eUsage & amf::AMF_SURFACE_USAGE_LINEAR)) {
            throw std::runtime_error("Expected a linear AMF Vulkan 4:2:0 allocation");
        }

        // Match the AMF runtime's default linear NV12 image on the same physical device.
        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external.handleTypes = handleType;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {width, height, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        info.tiling = VK_IMAGE_TILING_LINEAR;
        info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
        check(vkCreateImage(device, &info, nullptr, &image), "Create AMF 4:2:0 import image");

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, image, &req);
        auto requirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
            vkGetDeviceProcAddr(amfDevice->native.hDevice, "vkGetImageMemoryRequirements")
        );
        VkMemoryRequirements original{};
        requirements(amfDevice->native.hDevice, native->hImage, &original);
        if (req.size != original.size || req.alignment != original.alignment) {
            throw std::runtime_error("Incompatible AMF 4:2:0 image allocation");
        }
        req.memoryTypeBits &= original.memoryTypeBits;
        VkMemoryGetWin32HandleInfoKHR exportInfo{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
        exportInfo.memory = native->hMemory;
        exportInfo.handleType = handleType;
        HANDLE handle{};
        check(
            amfDevice->exportMemory(amfDevice->native.hDevice, &exportInfo, &handle),
            "Export AMF 4:2:0 NT handle"
        );
        std::unique_ptr<void, decltype(&CloseHandle)> close(handle, CloseHandle);
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = image;
        VkImportMemoryWin32HandleInfoKHR import{
            VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated
        };
        import.handleType = handleType;
        import.handle = handle;
        memoryAllocation.allocate(owner->physicalDevice(), adapter, req, &import);
        check(vkBindImageMemory(device, image, memoryAllocation.handle, 0), "Bind shared AMF 4:2:0");
    }
};

struct AmfExport final : ITextureExport, video_device::HardwareDeviceProvider {
    std::shared_ptr<AmfDevice> device = std::make_shared<AmfDevice>();
    uint64_t adapter{};

    AVBufferRef* refDevice() const override {
        // The logical Vulkan device must outlive all references to the AMF context.
        using DevicePin = std::shared_ptr<AmfDevice>;
        auto pin = std::make_unique<DevicePin>(device);
        auto* ref = device->ref;
        auto* refCopy = av_buffer_create(
            ref->data, ref->size, [](void* opaque, uint8_t*) { delete static_cast<DevicePin*>(opaque); },
            pin.get(), AV_BUFFER_FLAG_READONLY
        );
        if (!refCopy) {
            throw std::bad_alloc();
        }
        pin.release();
        return refCopy;
    }

    std::shared_ptr<SharedTexture> create420(uint32_t width, uint32_t height, bool p010) override {
        auto slot = std::make_shared<AmfSlot>();
        slot->amfDevice = device;
        slot->allocate(device->owner);
        slot->share(adapter, width, height, p010);
        slot->shareSemaphore();
        return slot;
    }
};
} // namespace

struct VulkanToAmfFactory final
    : TextureTransferFactory<TextureApi::Vulkan, TextureApi::Amf, VulkanExportDesc> {
    std::shared_ptr<ITextureTransfer> build(const VulkanExportDesc& options) const override {
        auto transfer = std::make_shared<AmfExport>();
        transfer->adapter = options.adapterLuid();
        transfer->device->init(options.vk);
        return transfer;
    }
};

const ITextureTransferFactory& vulkanToAmfFactory() {
    static const VulkanToAmfFactory factory;
    return factory;
}
} // namespace heisenberg::renderer::interop
