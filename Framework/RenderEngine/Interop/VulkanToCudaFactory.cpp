#include "ITextureTransferFactory.hpp"
#include "FFmpegHardwareBridge.hpp"

#include <ffnvcodec/dynlink_cuda.h>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_cuda.h>
}

namespace heisenberg::renderer::interop {
namespace {
void cudaCheck(CUresult status, const char* op) {
    if (status != CUDA_SUCCESS) {
        throw std::runtime_error(std::string(op) + " failed, CUDA status " + std::to_string(status));
    }
}

struct Cuda {
    HMODULE module = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    AVBufferRef* device = nullptr;
    CUcontext context{};

    template <class T> T* load(const char* name) {
        auto fn = module ? GetProcAddress(module, name) : nullptr;
        if (!fn) {
            throw std::runtime_error(std::string("Missing CUDA driver entry ") + name);
        }
        return reinterpret_cast<T*>(fn);
    }

    tcuCtxPushCurrent_v2* push{};
    tcuCtxPopCurrent_v2* pop{};
    tcuImportExternalMemory* importMemory{};
    tcuExternalMemoryGetMappedBuffer* map{};
    tcuMemFree_v2* freeBuffer{};
    tcuDestroyExternalMemory* destroy{};

    ~Cuda() {
        av_buffer_unref(&device);
        if (module) {
            FreeLibrary(module);
        }
    }

    void open(uint64_t adapter) {
        push = load<tcuCtxPushCurrent_v2>("cuCtxPushCurrent_v2");
        pop = load<tcuCtxPopCurrent_v2>("cuCtxPopCurrent_v2");
        importMemory = load<tcuImportExternalMemory>("cuImportExternalMemory");
        map = load<tcuExternalMemoryGetMappedBuffer>("cuExternalMemoryGetMappedBuffer");
        freeBuffer = load<tcuMemFree_v2>("cuMemFree_v2");
        destroy = load<tcuDestroyExternalMemory>("cuDestroyExternalMemory");
        cudaCheck(load<tcuInit>("cuInit")(0), "cuInit");
        int count = 0;
        cudaCheck(load<tcuDeviceGetCount>("cuDeviceGetCount")(&count), "cuDeviceGetCount");
        auto get = load<tcuDeviceGet>("cuDeviceGet");
        auto luid = load<tcuDeviceGetLuid>("cuDeviceGetLuid");
        for (int index = 0; index < count; ++index) {
            CUdevice gpu{};
            uint64_t id{};
            unsigned mask{};
            if (get(&gpu, index) || luid(reinterpret_cast<char*>(&id), &mask, gpu) || mask != 1 ||
                id != adapter) {
                continue;
            }
            if (av_hwdevice_ctx_create(
                    &device, AV_HWDEVICE_TYPE_CUDA, std::to_string(index).c_str(), nullptr, 0
                ) < 0) {
                throw std::runtime_error("FFmpeg CUDA device creation failed");
            }
            auto* hw = reinterpret_cast<AVHWDeviceContext*>(device->data);
            context = static_cast<AVCUDADeviceContext*>(hw->hwctx)->cuda_ctx;
            return;
        }
        throw std::runtime_error("No CUDA device matching Vulkan LUID");
    }
};

struct Mapping final : SharedTexture {
    std::shared_ptr<Cuda> cuda;
    // Keep the NT handle unique while this allocation is registered.
    std::unique_ptr<void, decltype(&CloseHandle)> exported{nullptr, CloseHandle};
    CUexternalMemory memory{};
    CUdeviceptr ptr{};

    ~Mapping() override {
        if (memory && cuda->push(cuda->context) == CUDA_SUCCESS) {
            if (ptr) {
                cuda->freeBuffer(ptr);
            }
            cuda->destroy(memory);
            CUcontext previous{};
            cuda->pop(&previous);
        }
    }

    uint32_t pitch{}, bytesPerSample{};

    size_t lumaBytes{};

    void share(uint64_t adapter, uint64_t bytes) {
        VkExternalMemoryBufferCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
        externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.pNext = &externalInfo;
        bufferInfo.size = bytes;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(device, &bufferInfo, nullptr, &output), "Create shared CUDA buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, output, &req);
        VkExportMemoryAllocateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
        exportInfo.handleTypes = externalInfo.handleTypes;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.buffer = output;
        dedicated.pNext = &exportInfo;
        memoryAllocation.allocate(owner->physicalDevice(), adapter, req, &dedicated);
        check(vkBindBufferMemory(device, output, memoryAllocation.handle, 0), "Bind shared CUDA buffer");

        auto exportHandle = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
            vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR")
        );
        if (!exportHandle) {
            throw std::runtime_error("Missing Win32 external memory extension");
        }
        VkMemoryGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
        info.memory = memoryAllocation.handle;
        info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        HANDLE handle{};
        check(exportHandle(device, &info, &handle), "Export encoder input NT handle");
        exported.reset(handle);
        cudaCheck(cuda->push(cuda->context), "cuCtxPushCurrent");

        struct Pop {
            Cuda& api;

            ~Pop() {
                CUcontext previous{};
                api.pop(&previous);
            }
        } pop{*cuda};

        CUDA_EXTERNAL_MEMORY_HANDLE_DESC desc{};
        desc.type = CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32;
        desc.handle.win32.handle = handle;
        desc.size = memoryAllocation.size;
        desc.flags = 1; // CUDA_EXTERNAL_MEMORY_DEDICATED
        cudaCheck(cuda->importMemory(&memory, &desc), "cuImportExternalMemory");
        CUDA_EXTERNAL_MEMORY_BUFFER_DESC range{};
        range.size = bytes;
        cudaCheck(cuda->map(&ptr, memory, &range), "cuExternalMemoryGetMappedBuffer");
    }

    void recordCopy(
        VkCommandBuffer cmd,
        const vulkan::VulkanImageRef& y,
        const vulkan::VulkanImageRef& uv,
        uint32_t width,
        uint32_t height
    ) override {
        VkBufferMemoryBarrier ownership{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        ownership.buffer = output;
        ownership.size = VK_WHOLE_SIZE;
        if (copied) {
            ownership.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
            ownership.dstQueueFamilyIndex = owner->graphicsQueueFamily();
            ownership.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(
                cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                &ownership, 0, nullptr
            );
        }

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.bufferRowLength = pitch / bytesPerSample;
        region.imageExtent = {width, height, 1};
        vkCmdCopyImageToBuffer(cmd, y.image, y.layout, output, 1, &region);

        region.bufferOffset = VkDeviceSize(pitch) * height;
        region.bufferRowLength = pitch / (2 * bytesPerSample);
        region.imageExtent = {width / 2, height / 2, 1};
        vkCmdCopyImageToBuffer(cmd, uv.image, uv.layout, output, 1, &region);

        ownership.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ownership.dstAccessMask = 0;
        ownership.srcQueueFamilyIndex = owner->graphicsQueueFamily();
        ownership.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 1,
            &ownership, 0, nullptr
        );
    }

    NativeTextureView nativeView() override {
        return {
            reinterpret_cast<uint8_t*>(ptr), reinterpret_cast<uint8_t*>(ptr + lumaBytes),
            static_cast<int>(pitch), lumaBytes * 3 / 2
        };
    }
};

struct CudaExport final : ITextureExport, video_device::HardwareDeviceProvider {
    std::shared_ptr<Cuda> driver = std::make_shared<Cuda>();
    std::shared_ptr<VulkanContext> vk;
    uint64_t adapter{};

    AVBufferRef* refDevice() const override {
        return av_buffer_ref(driver->device);
    }

    std::shared_ptr<SharedTexture> create420(uint32_t width, uint32_t height, bool p010) override {
        auto slot = std::make_shared<Mapping>();
        slot->cuda = driver;
        slot->bytesPerSample = p010 ? 2 : 1;
        const auto pitch = (width * slot->bytesPerSample + 255u) & ~255u;
        slot->lumaBytes = size_t(pitch) * height;
        slot->pitch = pitch;
        slot->allocate(vk);
        slot->share(adapter, slot->lumaBytes * 3 / 2);
        return slot;
    }
};
} // namespace

struct VulkanToCudaFactory final
    : TextureTransferFactory<TextureApi::Vulkan, TextureApi::Cuda, VulkanExportDesc> {
    std::shared_ptr<ITextureTransfer> build(const VulkanExportDesc& options) const override {
        auto transfer = std::make_shared<CudaExport>();
        transfer->adapter = options.adapterLuid();
        transfer->vk = options.vk;
        transfer->driver->open(transfer->adapter);
        return transfer;
    }
};

const ITextureTransferFactory& vulkanToCudaFactory() {
    static const VulkanToCudaFactory factory;
    return factory;
}
} // namespace heisenberg::renderer::interop
