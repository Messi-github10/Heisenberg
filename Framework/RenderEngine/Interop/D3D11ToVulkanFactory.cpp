#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>
#include <Resources/ResourceSystem.hpp>

#include "ITextureTransferFactory.hpp"
#include <Common/NonCopy.hpp>

#include <Utiles/Logger/Logger.hpp>

#include <RenderEngine/Backend/LibPlacebo/PlaceboColorSpace.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>

#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <volk.h>

#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

extern "C" {
#include <libplacebo/d3d11.h>
#include <libplacebo/colorspace.h>
#include <libplacebo/gpu.h>
#include <libplacebo/renderer.h>
}

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include <memory>

namespace heisenberg::renderer {
class D3D11ToVulkanPool final : public NonCopy, public interop::ITextureImport {
  public:
    ~D3D11ToVulkanPool() override;

    bool importFrame(const AVFrame*, ImportedFrame&) override;
    void releaseFrame(const vulkan::VulkanImageRef& borrowed, const vulkan::VulkanSyncPoint& done) override;

  private:
    friend struct D3D11ToVulkanFactory;
    D3D11ToVulkanPool();
    bool init(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        VkDevice vkDevice,
        VkPhysicalDevice vkPhysicalDevice,
        VkQueue graphicsQueue,
        uint32_t graphicsQueueFamily,
        int width,
        int height
    );
    void shutdown();

    bool processFrame(const AVFrame* hwFrame, vulkan::VulkanImageRef& out);
    bool processRgbFrame(const AVFrame* hwFrame, vulkan::VulkanImageRef& out);
    bool resize(int width, int height);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

namespace {

constexpr size_t kFramePoolSize = D3D11ToVulkanPool::poolSize;

void logTextureDesc(const char* name, ID3D11Texture2D* texture) {
    if (!texture) {
        LOG_ERROR("D3D11ToVulkanPool: {} texture is null", name);
        return;
    }

    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    LOG_INFO(
        "D3D11ToVulkanPool: {} desc: {}x{} format={} mip={} array={} "
        "bind=0x{:x} misc=0x{:x} usage={} samples={}",
        name, desc.Width, desc.Height, static_cast<int>(desc.Format), desc.MipLevels, desc.ArraySize,
        desc.BindFlags, desc.MiscFlags, static_cast<int>(desc.Usage), desc.SampleDesc.Count
    );
}

uint32_t findMemoryType(VkPhysicalDevice physicalDevice, uint32_t typeBits, VkMemoryPropertyFlags preferred) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);

    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 &&
            (properties.memoryTypes[i].propertyFlags & preferred) == preferred) {
            return i;
        }
    }

    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0) {
            return i;
        }
    }

    return UINT32_MAX;
}

bool createTimelineSemaphore(
    VkDevice device,
    VkSemaphore* out,
    VkExternalSemaphoreHandleTypeFlags exportTypes = 0
) {
    VkSemaphoreTypeCreateInfo typeInfo{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    typeInfo.initialValue = 0;

    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    exportInfo.handleTypes = exportTypes;
    if (exportTypes != 0) {
        typeInfo.pNext = &exportInfo;
    }

    VkSemaphoreCreateInfo createInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    createInfo.pNext = &typeInfo;
    return vkCreateSemaphore(device, &createInfo, nullptr, out) == VK_SUCCESS;
}

bool signalD3D11Fence(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    ID3D11Fence* fence,
    uint64_t value
) {
    std::lock_guard guard(D3D11Context::access(device));
    ID3D11DeviceContext4* context4 = nullptr;
    if (context && SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&context4)))) {
        const auto status = context4->Signal(fence, value);
        context4->Release();
        if (FAILED(status)) {
            return false;
        }
        context->Flush();
        return true;
    }
    return false;
}

} // namespace

struct D3D11ToVulkanPool::Impl {
    struct FrameResource {
        // The imported VkDeviceMemory aliases this texture. Only reserve
        // additional bytes if the driver's requirement exceeds the estimate.
        resource::Allocation textureBytes, alignmentBytes, cropBytes;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> crop;
        ID3D11Texture2D* sharedTexture = nullptr;
        HANDLE sharedHandle = nullptr;

        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;

        ID3D11Fence* d3dFence = nullptr;
        HANDLE fenceHandle = nullptr;
        VkSemaphore d3dDoneSemaphore = VK_NULL_HANDLE;
        uint64_t fenceValue = 0;
        // A command submission does not release a decoder slice. Hold the
        // AVBufferRef ticket until the D3D read signals this slot's fence.
        std::shared_ptr<AVFrame> input;
        HANDLE completed{};
        PTP_WAIT wait{};

        // Slots have stable addresses until shutdown. Drain callbacks before
        // rearming the event or touching the retained frame on this thread.
        void drain() {
            if (wait) {
                SetThreadpoolWait(wait, nullptr, nullptr);
                WaitForThreadpoolWaitCallbacks(wait, TRUE);
                input.reset();
            }
        }

        void retireInput() {
            if (!input) {
                return;
            }
            ResetEvent(completed);
            if (SUCCEEDED(d3dFence->SetEventOnCompletion(fenceValue, completed))) {
                SetThreadpoolWait(wait, completed, nullptr);
            }
            // If registration fails, acquireSlot still checks the fence
            // before draining this slot. Never block the render thread here.
        }

        VkSemaphore reuseSemaphore = VK_NULL_HANDLE;
        uint64_t reuseValue = 0;
        uint64_t borrowedGeneration = 0;
        // Both commands are covered by the signal at the end of this slot's
        // release submission. Other slots can be recorded independently.
        VkCommandBuffer acquireCommand{};
        VkCommandBuffer releaseCommand{};
    };

    resource::Domain local{resource::Kind::Local};
    ID3D11Device* d3dDevice = nullptr;
    ID3D11DeviceContext* d3dContext = nullptr;
    VkDevice vkDevice = VK_NULL_HANDLE;
    VkPhysicalDevice vkPhysicalDevice = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    uint32_t graphicsQueueFamily = VK_QUEUE_FAMILY_IGNORED;

    resource::PlaceboVideoSession session;
    pl_gpu gpu = nullptr;

    int width = 0;
    int height = 0;
    uint64_t diagnosticFrames = 0;
    std::vector<FrameResource> frames;
    size_t nextSlot = 0;

    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkSemaphore readySemaphore = VK_NULL_HANDLE;
    uint64_t readyValue = 0;

    bool temporary = false;

    void classifyFailure(VkResult result) {
        temporary = result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY;
        if (result == VK_ERROR_DEVICE_LOST) {
            resource::applicationResources().reportVulkanLoss(result, "D3D11 texture import");
        }
    }

    FrameResource* acquireSlot() {
        FrameResource* unused = nullptr;
        FrameResource* pending = nullptr;
        for (size_t i = 0; i < frames.size(); ++i) {
            auto& frame = frames[(nextSlot + i) % frames.size()];
            if (!frame.sharedTexture) {
                if (!unused) {
                    unused = &frame;
                }
                continue;
            }
            if (frame.borrowedGeneration) {
                continue;
            }
            if (frame.reuseValue) {
                uint64_t completed{};
                interop::check(
                    vkGetSemaphoreCounterValue(vkDevice, frame.reuseSemaphore, &completed),
                    "Cannot query shared texture timeline"
                );
                if (completed < frame.reuseValue) {
                    if (!pending) {
                        pending = &frame;
                    }
                    continue;
                }
            }
            if (frame.fenceValue && frame.d3dFence->GetCompletedValue() < frame.fenceValue) {
                continue;
            }
            frame.drain();
            nextSlot = (&frame - frames.data() + 1) % frames.size();
            return &frame;
        }

        if (unused) {
            if (createSharedTexture(*unused) && createFence(*unused) && importVulkanImage(*unused)) {
                return unused;
            }
            destroyFrame(*unused);
            if (!temporary) {
                return nullptr;
            }
        }
        // Under pressure prefer waiting for an existing submission to
        // evicting the whole pool or dropping a frame during export.
        if (pending) {
            VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            info.semaphoreCount = 1;
            info.pSemaphores = &pending->reuseSemaphore;
            info.pValues = &pending->reuseValue;
            const auto status = vkWaitSemaphores(vkDevice, &info, 2000000000ull);
            if (status != VK_TIMEOUT) {
                interop::check(status, "Cannot wait for shared texture");
                pending->drain();
                temporary = false;
                return pending;
            }
        }
        temporary = true;
        return nullptr;
    }

    bool exportToVulkan(FrameResource& frame, vulkan::VulkanImageRef& outputImage) {
        ++frame.fenceValue;
        if (!signalD3D11Fence(d3dDevice, d3dContext, frame.d3dFence, frame.fenceValue)) {
            return false;
        }

        frame.retireInput();

        const auto acquireCommand = frame.acquireCommand;
        if (vkResetCommandBuffer(acquireCommand, 0) != VK_SUCCESS) {
            return false;
        }

        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        if (vkBeginCommandBuffer(acquireCommand, &beginInfo) != VK_SUCCESS) {
            return false;
        }

        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = frame.reuseValue ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = graphicsQueueFamily;
        barrier.image = frame.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(
            acquireCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
            nullptr, 0, nullptr, 1, &barrier
        );

        if (vkEndCommandBuffer(acquireCommand) != VK_SUCCESS) {
            return false;
        }

        const uint64_t fenceValue = frame.fenceValue;
        const uint64_t nextReady = ++readyValue;

        VkTimelineSemaphoreSubmitInfo timelineInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        timelineInfo.waitSemaphoreValueCount = 1;
        timelineInfo.pWaitSemaphoreValues = &fenceValue;
        timelineInfo.signalSemaphoreValueCount = 1;
        timelineInfo.pSignalSemaphoreValues = &nextReady;

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.pNext = &timelineInfo;
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &frame.d3dDoneSemaphore;
        submitInfo.pWaitDstStageMask = &waitStage;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &acquireCommand;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &readySemaphore;

        const auto result = synchronizedQueueSubmit(graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
        if (result != VK_SUCCESS) {
            classifyFailure(result);
            return false;
        }

        outputImage = {};
        outputImage.image = frame.image;
        outputImage.view = frame.view;
        outputImage.vkFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        outputImage.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
        outputImage.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        outputImage.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        outputImage.queueFamilyIndex = graphicsQueueFamily;
        outputImage.ready = {readySemaphore, nextReady};
        outputImage.generation = frame.borrowedGeneration = nextReady;
        outputImage.contract = {
            effects::ImageType::RGBA16F, effects::ColorPrimaries::unknown, effects::ColorTransfer::unknown,
            effects::AlphaMode::straight
        };

        return true;
    }

    bool createSharedTexture(FrameResource& frame) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        if (width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
            return false;
        }
        const auto bytes = uint64_t(width) * height * 8;
        auto room = resource::applicationResources().reserve({{local, bytes}}, {"D3D11 shared RGBA"});
        if (!room) {
            temporary = room.error == resource::Error::WouldBlock;
            return false;
        }
        const HRESULT hr = d3dDevice->CreateTexture2D(&desc, nullptr, &frame.sharedTexture);
        if (FAILED(hr)) {
            temporary = hr == E_OUTOFMEMORY;
            LOG_ERROR("D3D11ToVulkanPool: CreateTexture2D failed (0x{:08x})", static_cast<unsigned>(hr));
            return false;
        }
        frame.textureBytes = room.value.commit(local, bytes);
        return bool(frame.textureBytes);
    }

    bool createFence(FrameResource& frame) {
        frame.completed = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        frame.wait = CreateThreadpoolWait(
            [](PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT) {
                auto& slot = *static_cast<FrameResource*>(context);
                if (slot.d3dFence->GetCompletedValue() >= slot.fenceValue) {
                    slot.input.reset();
                }
            },
            &frame, nullptr
        );
        if (!frame.completed || !frame.wait) {
            return false;
        }
        const auto importSemaphore = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(
            vkGetDeviceProcAddr(vkDevice, "vkImportSemaphoreWin32HandleKHR")
        );

        if (!importSemaphore) {
            return false;
        }

        ID3D11Device5* device5 = nullptr;
        if (FAILED(d3dDevice->QueryInterface(IID_PPV_ARGS(&device5)))) {
            return false;
        }

        const HRESULT fenceResult =
            device5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&frame.d3dFence));
        device5->Release();
        if (FAILED(fenceResult)) {
            return false;
        }

        if (FAILED(frame.d3dFence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &frame.fenceHandle))) {
            return false;
        }

        if (!createTimelineSemaphore(vkDevice, &frame.d3dDoneSemaphore)) {
            return false;
        }

        VkImportSemaphoreWin32HandleInfoKHR importInfo{
            VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR
        };
        importInfo.semaphore = frame.d3dDoneSemaphore;
        importInfo.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
        importInfo.handle = frame.fenceHandle;
        if (importSemaphore(vkDevice, &importInfo) != VK_SUCCESS) {
            return false;
        }

        // Importing a Win32 NT handle retains the payload, but ownership
        // of the original handle stays with the application.
        CloseHandle(frame.fenceHandle);
        frame.fenceHandle = nullptr;
        return createTimelineSemaphore(vkDevice, &frame.reuseSemaphore);
    }

    bool importVulkanImage(FrameResource& frame) {
        if (frame.image != VK_NULL_HANDLE) {
            return true;
        }

        LOG_INFO(
            "D3D11ToVulkanPool: importing shared texture (handle={})",
            static_cast<const void*>(frame.sharedHandle)
        );

        IDXGIResource1* resource = nullptr;
        if (FAILED(frame.sharedTexture->QueryInterface(IID_PPV_ARGS(&resource)))) {
            return false;
        }
        const HRESULT handleResult = resource->CreateSharedHandle(
            nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &frame.sharedHandle
        );
        resource->Release();
        if (FAILED(handleResult)) {
            LOG_ERROR(
                "D3D11ToVulkanPool: CreateSharedHandle failed (0x{:08x})", static_cast<unsigned>(handleResult)
            );
            return false;
        }

        DWORD handleFlags = 0;
        const BOOL handleInfoOk = GetHandleInformation(frame.sharedHandle, &handleFlags);
        LOG_INFO(
            "D3D11ToVulkanPool: shared NT handle created={} valid={} "
            "flags=0x{:x}",
            static_cast<const void*>(frame.sharedHandle), handleInfoOk ? 1 : 0, handleFlags
        );

        uint32_t handleMemoryTypeBits = 0;
        const auto getHandleProperties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            vkGetDeviceProcAddr(vkDevice, "vkGetMemoryWin32HandlePropertiesKHR")
        );
        if (getHandleProperties) {
            VkMemoryWin32HandlePropertiesKHR handleProperties{
                VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR
            };
            const VkResult propertiesResult = getHandleProperties(
                vkDevice, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, frame.sharedHandle,
                &handleProperties
            );
            LOG_INFO(
                "D3D11ToVulkanPool: D3D11 texture handle properties "
                "result={} memoryTypeBits=0x{:x}",
                static_cast<int>(propertiesResult), handleProperties.memoryTypeBits
            );
            if (propertiesResult == VK_SUCCESS) {
                handleMemoryTypeBits = handleProperties.memoryTypeBits;
            }
        } else {
            LOG_WARN(
                "D3D11ToVulkanPool: vkGetMemoryWin32HandlePropertiesKHR "
                "is unavailable"
            );
        }

        VkExternalMemoryImageCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;

        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.pNext = &externalInfo;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        imageInfo.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        const VkResult createImageResult = vkCreateImage(vkDevice, &imageInfo, nullptr, &frame.image);
        if (createImageResult != VK_SUCCESS) {
            classifyFailure(createImageResult);
            LOG_ERROR("D3D11ToVulkanPool: vkCreateImage failed ({})", static_cast<int>(createImageResult));
            destroyVulkan(frame);
            return false;
        }

        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(vkDevice, frame.image, &requirements);
        if (requirements.size > frame.textureBytes->bytes && !frame.alignmentBytes) {
            const auto extra = requirements.size - frame.textureBytes->bytes;
            auto room = resource::applicationResources().reserve({{local, extra}}, {"RGBA alignment"});
            if (!room) {
                temporary = room.error == resource::Error::WouldBlock;
                return false;
            }
            frame.alignmentBytes = room.value.commit(local, extra);
        }
        const uint32_t compatibleTypeBits = handleMemoryTypeBits != 0
                                                ? (requirements.memoryTypeBits & handleMemoryTypeBits)
                                                : requirements.memoryTypeBits;
        LOG_INFO(
            "D3D11ToVulkanPool: Vulkan image memory requirements: size={} "
            "alignment={} typeBits=0x{:x} handleTypeBits=0x{:x} "
            "compatibleTypeBits=0x{:x}",
            requirements.size, requirements.alignment, requirements.memoryTypeBits, handleMemoryTypeBits,
            compatibleTypeBits
        );
        if (compatibleTypeBits == 0) {
            LOG_ERROR(
                "D3D11ToVulkanPool: no Vulkan memory type is compatible "
                "with both the image and imported D3D11 handle"
            );
            destroyVulkan(frame);
            return false;
        }
        uint32_t memoryType =
            findMemoryType(vkPhysicalDevice, compatibleTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memoryType == UINT32_MAX) {
            memoryType = findMemoryType(vkPhysicalDevice, compatibleTypeBits, 0);
        }
        if (memoryType == UINT32_MAX) {
            LOG_ERROR("D3D11ToVulkanPool: no compatible Vulkan memory type");
            destroyVulkan(frame);
            return false;
        }
        LOG_INFO("D3D11ToVulkanPool: selected Vulkan memory type {}", memoryType);

        VkImportMemoryWin32HandleInfoKHR importInfo{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        importInfo.handle = frame.sharedHandle;

        VkMemoryDedicatedAllocateInfo dedicatedInfo{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicatedInfo.image = frame.image;
        dedicatedInfo.pNext = &importInfo;

        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.pNext = &dedicatedInfo;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = memoryType;
        const VkResult allocateResult = vkAllocateMemory(vkDevice, &allocation, nullptr, &frame.memory);
        if (allocateResult != VK_SUCCESS) {
            classifyFailure(allocateResult);
            LOG_ERROR("D3D11ToVulkanPool: vkAllocateMemory failed ({})", static_cast<int>(allocateResult));
            destroyVulkan(frame);
            return false;
        }
        const VkResult bindResult = vkBindImageMemory(vkDevice, frame.image, frame.memory, 0);
        if (bindResult != VK_SUCCESS) {
            classifyFailure(bindResult);
            LOG_ERROR("D3D11ToVulkanPool: vkBindImageMemory failed ({})", static_cast<int>(bindResult));
            destroyVulkan(frame);
            return false;
        }

        CloseHandle(frame.sharedHandle);
        frame.sharedHandle = nullptr;

        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = frame.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        const VkResult viewResult = vkCreateImageView(vkDevice, &viewInfo, nullptr, &frame.view);
        if (viewResult != VK_SUCCESS) {
            classifyFailure(viewResult);
            LOG_ERROR("D3D11ToVulkanPool: vkCreateImageView failed ({})", static_cast<int>(viewResult));
            destroyVulkan(frame);
            return false;
        }
        LOG_INFO("D3D11ToVulkanPool: Vulkan shared image import succeeded");
        return true;
    }

    void destroyVulkan(FrameResource& frame) {
        if (frame.view) {
            vkDestroyImageView(vkDevice, frame.view, nullptr);
        }

        if (frame.image) {
            vkDestroyImage(vkDevice, frame.image, nullptr);
        }

        if (frame.memory) {
            vkFreeMemory(vkDevice, frame.memory, nullptr);
        }

        frame.view = VK_NULL_HANDLE;
        frame.image = VK_NULL_HANDLE;
        frame.memory = VK_NULL_HANDLE;

        if (frame.sharedHandle) {
            CloseHandle(frame.sharedHandle);
        }

        frame.sharedHandle = nullptr;
    }

    void destroyFrame(FrameResource& frame) {
        frame.drain();
        if (frame.wait) {
            CloseThreadpoolWait(frame.wait);
        }
        if (frame.completed) {
            CloseHandle(frame.completed);
        }
        frame.wait = nullptr;
        frame.completed = nullptr;
        destroyVulkan(frame);
        if (frame.reuseSemaphore) {
            vkDestroySemaphore(vkDevice, frame.reuseSemaphore, nullptr);
            frame.reuseSemaphore = VK_NULL_HANDLE;
        }

        if (frame.d3dDoneSemaphore) {
            vkDestroySemaphore(vkDevice, frame.d3dDoneSemaphore, nullptr);
            frame.d3dDoneSemaphore = VK_NULL_HANDLE;
        }

        if (frame.fenceHandle) {
            CloseHandle(frame.fenceHandle);
        }

        frame.fenceHandle = nullptr;

        if (frame.d3dFence) {
            frame.d3dFence->Release();
        }

        frame.d3dFence = nullptr;

        if (frame.sharedTexture) {
            frame.sharedTexture->Release();
        }

        frame.sharedTexture = nullptr;
        frame.alignmentBytes.reset();
        frame.textureBytes.reset();
    }
};

D3D11ToVulkanPool::D3D11ToVulkanPool() : impl_(std::make_unique<Impl>()) {}

D3D11ToVulkanPool::~D3D11ToVulkanPool() {
    shutdown();
}

struct D3D11ToVulkanFactory final : interop::TextureTransferFactory<
                                        interop::TextureApi::D3D11,
                                        interop::TextureApi::Vulkan,
                                        interop::D3D11ImportDesc> {
    std::shared_ptr<interop::ITextureTransfer> build(const interop::D3D11ImportDesc& options) const override {
        const auto& [device, context, vk, width, height] = options;
        if (!device || !context || !vk.device || !vk.physicalDevice || !vk.queue || width <= 0 ||
            height <= 0) {
            throw std::invalid_argument("Invalid D3D11 import context or extent");
        }
        auto pool = std::shared_ptr<D3D11ToVulkanPool>(new D3D11ToVulkanPool());
        if (!pool->init(
                device, context, vk.device, vk.physicalDevice, vk.queue, vk.queueFamilyIndex, width, height
            )) {
            return {};
        }
        return pool;
    }
};

const interop::ITextureTransferFactory& interop::d3d11ToVulkanFactory() {
    static const D3D11ToVulkanFactory factory;
    return factory;
}

bool D3D11ToVulkanPool::init(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    VkDevice vkDevice,
    VkPhysicalDevice vkPhysicalDevice,
    VkQueue graphicsQueue,
    uint32_t graphicsQueueFamily,
    int width,
    int height
) {
    if (!device || !context || !vkDevice || !vkPhysicalDevice || !graphicsQueue || width <= 0 ||
        height <= 0) {
        return false;
    }

    shutdown();

    impl_->d3dDevice = device;
    impl_->d3dContext = context;
    impl_->vkDevice = vkDevice;
    impl_->vkPhysicalDevice = vkPhysicalDevice;
    impl_->graphicsQueue = graphicsQueue;
    impl_->graphicsQueueFamily = graphicsQueueFamily;
    impl_->width = width;
    impl_->height = height;

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    DXGI_ADAPTER_DESC adapterDesc{};
    bool adapterLuidValid = false;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
        SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&adapterDesc))) {
        adapterLuidValid = true;
    }

    if (adapter) {
        adapter->Release();
    }

    if (dxgiDevice) {
        dxgiDevice->Release();
    }

    VkPhysicalDeviceIDProperties idProperties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties2.pNext = &idProperties;
    vkGetPhysicalDeviceProperties2(vkPhysicalDevice, &properties2);
    if (!adapterLuidValid || !idProperties.deviceLUIDValid || idProperties.deviceNodeMask != 1) {
        shutdown();
        return false;
    }
    std::memcpy(&impl_->local.adapter, &adapterDesc.AdapterLuid, sizeof(impl_->local.adapter));
    {
        LUID vulkanLuid{};
        static_assert(sizeof(vulkanLuid) == VK_LUID_SIZE);
        std::memcpy(&vulkanLuid, idProperties.deviceLUID, sizeof(vulkanLuid));
        if (adapterDesc.AdapterLuid.LowPart != vulkanLuid.LowPart ||
            adapterDesc.AdapterLuid.HighPart != vulkanLuid.HighPart) {
            LOG_ERROR("D3D11ToVulkanPool: D3D11/Vulkan adapter LUID mismatch");
            shutdown();
            return false;
        }
    }

    if (!impl_->session.acquire(device, true)) {
        shutdown();
        return false;
    }
    impl_->gpu = impl_->session.gpu();

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = graphicsQueueFamily;
    if (vkCreateCommandPool(vkDevice, &poolInfo, nullptr, &impl_->commandPool) != VK_SUCCESS) {
        shutdown();
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocInfo.commandPool = impl_->commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 2 * kFramePoolSize;
    VkCommandBuffer commands[2 * kFramePoolSize]{};
    if (vkAllocateCommandBuffers(vkDevice, &allocInfo, commands) != VK_SUCCESS) {
        shutdown();
        return false;
    }

    if (!createTimelineSemaphore(vkDevice, &impl_->readySemaphore)) {
        shutdown();
        return false;
    }

    impl_->frames.resize(kFramePoolSize);
    for (size_t i = 0; i < kFramePoolSize; ++i) {
        auto& frame = impl_->frames[i];
        frame.acquireCommand = commands[2 * i];
        frame.releaseCommand = commands[2 * i + 1];
    }

    LOG_INFO("D3D11ToVulkanPool: initialized {}x{} (pool {})", width, height, kFramePoolSize);
    return true;
}

void D3D11ToVulkanPool::shutdown() {
    if (!impl_) {
        return;
    }
    if (impl_->vkDevice) {
        if (impl_->graphicsQueue) {
            synchronizedQueueWaitIdle(impl_->graphicsQueue);
        }

        synchronizedDeviceWaitIdle(impl_->vkDevice);
    }

    for (auto& frame : impl_->frames) {
        impl_->destroyFrame(frame);
    }

    impl_->frames.clear();

    if (impl_->readySemaphore) {
        vkDestroySemaphore(impl_->vkDevice, impl_->readySemaphore, nullptr);
        impl_->readySemaphore = VK_NULL_HANDLE;
    }

    if (impl_->commandPool) {
        vkDestroyCommandPool(impl_->vkDevice, impl_->commandPool, nullptr);
    }

    impl_->commandPool = VK_NULL_HANDLE;

    impl_->session.reset();
    impl_->gpu = nullptr;
    impl_->d3dDevice = nullptr;
    impl_->d3dContext = nullptr;
    impl_->vkDevice = VK_NULL_HANDLE;
    impl_->vkPhysicalDevice = VK_NULL_HANDLE;
    impl_->graphicsQueue = VK_NULL_HANDLE;
    impl_->graphicsQueueFamily = VK_QUEUE_FAMILY_IGNORED;
    impl_->width = 0;
    impl_->height = 0;
    impl_->nextSlot = 0;
    impl_->readyValue = 0;
}

bool D3D11ToVulkanPool::resize(int width, int height) {
    if (!impl_ || width <= 0 || height <= 0) {
        return false;
    }
    if (impl_->width == width && impl_->height == height) {
        return true;
    }

    ID3D11Device* device = impl_->d3dDevice;
    ID3D11DeviceContext* context = impl_->d3dContext;
    VkDevice vkDevice = impl_->vkDevice;
    VkPhysicalDevice physicalDevice = impl_->vkPhysicalDevice;
    VkQueue queue = impl_->graphicsQueue;
    uint32_t queueFamily = impl_->graphicsQueueFamily;

    shutdown();

    return init(device, context, vkDevice, physicalDevice, queue, queueFamily, width, height);
}

bool D3D11ToVulkanPool::importFrame(const AVFrame* frame, ImportedFrame& out) {
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) {
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    reinterpret_cast<ID3D11Texture2D*>(frame->data[0])->GetDesc(&desc);
    const bool rgb = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    out.dxgiFormat = static_cast<int>(desc.Format);
    out.gpuCopy = rgb || desc.Width != UINT(frame->width) || desc.Height != UINT(frame->height);
    impl_->temporary = false;
    const bool ok = rgb ? processRgbFrame(frame, out.image) : processFrame(frame, out.image);
    out.temporary = impl_->temporary && SUCCEEDED(impl_->d3dDevice->GetDeviceRemovedReason());
    return ok;
}

bool D3D11ToVulkanPool::processFrame(const AVFrame* hwFrame, vulkan::VulkanImageRef& out) {
    if (!impl_ || !hwFrame || hwFrame->format != AV_PIX_FMT_D3D11 || !hwFrame->data[0] ||
        impl_->frames.empty()) {
        return false;
    }

    auto* decoderTexture = reinterpret_cast<ID3D11Texture2D*>(hwFrame->data[0]);
    ID3D11Device* owner = nullptr;
    decoderTexture->GetDevice(&owner);
    const bool valid = owner && owner == impl_->d3dDevice && SUCCEEDED(owner->GetDeviceRemovedReason());
    if (owner) {
        owner->Release();
    }
    if (!valid) {
        return false;
    }
    int arraySlice = static_cast<int>(reinterpret_cast<intptr_t>(hwFrame->data[1]));
    D3D11_TEXTURE2D_DESC decoderDesc{};
    decoderTexture->GetDesc(&decoderDesc);
    if (arraySlice < 0 || static_cast<UINT>(arraySlice) >= decoderDesc.ArraySize) {
        return false;
    }
    std::shared_ptr<AVFrame> retained;
    if (hwFrame->hw_frames_ctx) {
        retained.reset(av_frame_clone(hwFrame), [](AVFrame* f) { av_frame_free(&f); });
        if (!retained) {
            return false;
        }
    }
    bool is10Bit = decoderDesc.Format == DXGI_FORMAT_P010;
    if (hwFrame->hw_frames_ctx) {
        auto* framesContext = reinterpret_cast<AVHWFramesContext*>(hwFrame->hw_frames_ctx->data);
        is10Bit = framesContext && framesContext->sw_format == AV_PIX_FMT_P010;
    }

    const uint64_t diagnosticFrame = ++impl_->diagnosticFrames;
    if (diagnosticFrame <= 3 || diagnosticFrame % 60 == 0) {
        LOG_INFO(
            "D3D11ToVulkanPool: frame#{} AVFrame: format={} size={}x{} "
            "data0={} data1={} arraySlice={} colorPrimaries={} "
            "colorTransfer={} colorspace={} range={} chroma={}",
            diagnosticFrame, hwFrame->format, hwFrame->width, hwFrame->height,
            static_cast<const void*>(hwFrame->data[0]), static_cast<const void*>(hwFrame->data[1]),
            arraySlice, static_cast<int>(hwFrame->color_primaries), static_cast<int>(hwFrame->color_trc),
            static_cast<int>(hwFrame->colorspace), static_cast<int>(hwFrame->color_range),
            static_cast<int>(hwFrame->chroma_location)
        );
        logTextureDesc("decoder", decoderTexture);
    }

    Impl::FrameResource* slot = impl_->acquireSlot();
    if (!slot) {
        return false;
    }
    Impl::FrameResource& frame = *slot;

    // D3D's multithread protection covers individual calls only. Two
    // libplacebo renderers share the immediate context, so bindings,
    // draw and cleanup must form one sequence. Never wait on Vulkan here.
    std::unique_lock renderLock(D3D11Context::access(impl_->d3dDevice));
    // Normalized shader coordinates address the full D3D resource, including
    // decoder padding. Use a visible-size surface to clamp chroma at the edges.
    const UINT w = hwFrame->width, h = hwFrame->height;
    if (decoderDesc.Width != w || decoderDesc.Height != h) {
        if ((w | h) & 1 || w > decoderDesc.Width || h > decoderDesc.Height) {
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        if (frame.crop) {
            frame.crop->GetDesc(&desc);
        }
        if (desc.Format != decoderDesc.Format || desc.Width != w || desc.Height != h) {
            frame.crop.Reset();
            frame.cropBytes.reset();
            desc = decoderDesc;
            desc.Width = w;
            desc.Height = h;
            desc.ArraySize = 1;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = 0;
            const auto bytes = uint64_t(w) * h * 3 / (is10Bit ? 1 : 2);
            auto ticket = resource::applicationResources().reserve({{impl_->local, bytes}}, {"D3D11 crop"});
            if (!ticket) {
                impl_->temporary = ticket.error == resource::Error::WouldBlock;
                return false;
            }
            const auto status = impl_->d3dDevice->CreateTexture2D(&desc, nullptr, &frame.crop);
            if (FAILED(status)) {
                impl_->temporary = status == E_OUTOFMEMORY;
                return false;
            }
            frame.cropBytes = ticket.value.commit(impl_->local, bytes);
        }
        const D3D11_BOX box{0, 0, 0, w, h, 1};
        impl_->d3dContext->CopySubresourceRegion(
            frame.crop.Get(), 0, 0, 0, 0, decoderTexture, arraySlice, &box
        );
        decoderTexture = frame.crop.Get();
        arraySlice = 0;
    }
    const int uvWidth = (hwFrame->width + 1) / 2;
    const int uvHeight = (hwFrame->height + 1) / 2;
    pl_d3d11_wrap_params yParams{};
    yParams.tex = decoderTexture;
    yParams.array_slice = arraySlice;
    yParams.fmt = is10Bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    yParams.w = hwFrame->width;
    yParams.h = hwFrame->height;
    pl_tex yTexture = pl_d3d11_wrap(impl_->gpu, &yParams);
    if (!yTexture) {
        LOG_ERROR("D3D11ToVulkanPool: failed to wrap decoder Y plane");
        return false;
    }

    pl_d3d11_wrap_params uvParams{};
    uvParams.tex = decoderTexture;
    uvParams.array_slice = arraySlice;
    uvParams.fmt = is10Bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    uvParams.w = uvWidth;
    uvParams.h = uvHeight;
    pl_tex uvTexture = pl_d3d11_wrap(impl_->gpu, &uvParams);
    if (!uvTexture) {
        LOG_ERROR("D3D11ToVulkanPool: failed to wrap decoder UV plane");
        pl_tex_destroy(impl_->gpu, &yTexture);
        return false;
    }

    pl_frame source{};
    source.color = colorSpaceFromAvFrame(hwFrame);
    source.crop = {0, 0, static_cast<float>(hwFrame->width), static_cast<float>(hwFrame->height)};
    source.repr.sys = colorSystemFromAvFrame(hwFrame);
    source.repr.levels =
        hwFrame->color_range == AVCOL_RANGE_JPEG ? PL_COLOR_LEVELS_FULL : PL_COLOR_LEVELS_LIMITED;
    source.repr.alpha = PL_ALPHA_NONE;
    source.num_planes = 2;
    source.planes[0].texture = yTexture;
    source.planes[0].components = 1;
    source.planes[0].component_mapping[0] = 0;
    source.planes[1].texture = uvTexture;
    source.planes[1].components = 2;
    source.planes[1].component_mapping[0] = 1;
    source.planes[1].component_mapping[1] = 2;
    pl_chroma_location chroma = PL_CHROMA_LEFT;
    switch (hwFrame->chroma_location) {
    case AVCHROMA_LOC_CENTER:
        chroma = PL_CHROMA_CENTER;
        break;
    case AVCHROMA_LOC_TOPLEFT:
        chroma = PL_CHROMA_TOP_LEFT;
        break;
    case AVCHROMA_LOC_TOP:
        chroma = PL_CHROMA_TOP_CENTER;
        break;
    case AVCHROMA_LOC_BOTTOMLEFT:
        chroma = PL_CHROMA_BOTTOM_LEFT;
        break;
    case AVCHROMA_LOC_BOTTOM:
        chroma = PL_CHROMA_BOTTOM_CENTER;
        break;
    default:
        break;
    }
    pl_frame_set_chroma_location(&source, chroma);

    if (is10Bit) {
        source.repr.bits.sample_depth = 16;
        source.repr.bits.color_depth = 10;
        source.repr.bits.bit_shift = 6;
    } else {
        source.repr.bits.sample_depth = 8;
        source.repr.bits.color_depth = 8;
        source.repr.bits.bit_shift = 0;
    }

    pl_d3d11_wrap_params dstParams{};
    dstParams.tex = frame.sharedTexture;
    pl_tex destination = pl_d3d11_wrap(impl_->gpu, &dstParams);
    if (!destination) {
        LOG_ERROR("D3D11ToVulkanPool: failed to wrap shared RGBA destination");
        pl_tex_destroy(impl_->gpu, &yTexture);
        pl_tex_destroy(impl_->gpu, &uvTexture);
        return false;
    }

    pl_frame target{};
    target.num_planes = 1;
    target.planes[0].texture = destination;
    target.planes[0].components = 3;
    target.planes[0].component_mapping[0] = 0;
    target.planes[0].component_mapping[1] = 1;
    target.planes[0].component_mapping[2] = 2;
    target.repr.sys = PL_COLOR_SYSTEM_RGB;
    target.repr.levels = PL_COLOR_LEVELS_FULL;
    source.color = workingColorSpace();
    target.color = source.color;
    target.crop = {0, 0, static_cast<float>(impl_->width), static_cast<float>(impl_->height)};

    if (diagnosticFrame <= 3 || diagnosticFrame % 60 == 0) {
        LOG_INFO(
            "D3D11ToVulkanPool: frame#{} source: planes={} repr.sys={} "
            "levels={} alpha={} bits={}/{}/{} color=({}, {}) crop={}x{}; "
            "target: planes={} components={} repr.sys={} levels={} "
            "alpha={} color=({}, {})",
            diagnosticFrame, source.num_planes, static_cast<int>(source.repr.sys),
            static_cast<int>(source.repr.levels), static_cast<int>(source.repr.alpha),
            source.repr.bits.sample_depth, source.repr.bits.color_depth, source.repr.bits.bit_shift,
            static_cast<int>(source.color.primaries), static_cast<int>(source.color.transfer),
            source.crop.x1 - source.crop.x0, source.crop.y1 - source.crop.y0, target.num_planes,
            target.planes[0].components, static_cast<int>(target.repr.sys),
            static_cast<int>(target.repr.levels), static_cast<int>(target.repr.alpha),
            static_cast<int>(target.color.primaries), static_cast<int>(target.color.transfer)
        );
    }

    const bool rendered =
        PlaceboRenderer::render(impl_->session.renderer(), &source, &target, PlaceboPass::Unpack);
    pl_tex_destroy(impl_->gpu, &yTexture);
    pl_tex_destroy(impl_->gpu, &uvTexture);
    pl_tex_destroy(impl_->gpu, &destination);
    renderLock.unlock();
    if (!rendered) {
        LOG_ERROR("D3D11ToVulkanPool: libplacebo D3D11 NV12->RGBA render failed");
        return false;
    }

    frame.input = std::move(retained);
    return impl_->exportToVulkan(frame, out);
}

bool D3D11ToVulkanPool::processRgbFrame(const AVFrame* hwFrame, vulkan::VulkanImageRef& out) {
    if (!impl_ || !hwFrame || hwFrame->format != AV_PIX_FMT_D3D11 || !hwFrame->data[0] ||
        impl_->frames.empty()) {
        return false;
    }

    auto* sourceTexture = reinterpret_cast<ID3D11Texture2D*>(hwFrame->data[0]);
    D3D11_TEXTURE2D_DESC sourceDesc{};
    sourceTexture->GetDesc(&sourceDesc);
    if (sourceDesc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) {
        return false;
    }
    if (static_cast<int>(sourceDesc.Width) != impl_->width ||
        static_cast<int>(sourceDesc.Height) != impl_->height) {
        return false;
    }

    Impl::FrameResource* slot = impl_->acquireSlot();

    if (!slot) {
        return false;
    }

    Impl::FrameResource& frame = *slot;
    {
        std::lock_guard guard(D3D11Context::access(impl_->d3dDevice));
        impl_->d3dContext->CopyResource(frame.sharedTexture, sourceTexture);
        impl_->d3dContext->Flush();
    }

    if (++impl_->diagnosticFrames <= 3 || impl_->diagnosticFrames % 60 == 0) {
        LOG_INFO(
            "D3D11ToVulkanPool: frame#{} Profile canvas {}x{} rgba16f", impl_->diagnosticFrames, impl_->width,
            impl_->height
        );
    }
    return impl_->exportToVulkan(frame, out);
}

void D3D11ToVulkanPool::releaseFrame(
    const vulkan::VulkanImageRef& borrowed,
    const vulkan::VulkanSyncPoint& done
) {
    if (!impl_ || !borrowed.generation || !done.valid() ||
        borrowed.ready.semaphore != impl_->readySemaphore) {
        return;
    }
    const auto found = std::find_if(impl_->frames.begin(), impl_->frames.end(), [&](const auto& slot) {
        return slot.image == borrowed.image && slot.borrowedGeneration == borrowed.generation;
    });
    if (found == impl_->frames.end()) {
        return;
    }
    auto& frame = *found;

    if (vkResetCommandBuffer(frame.releaseCommand, 0) != VK_SUCCESS) {
        return;
    }

    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(frame.releaseCommand, &beginInfo) != VK_SUCCESS) {
        return;
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = impl_->graphicsQueueFamily;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    barrier.image = frame.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(
        frame.releaseCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
        nullptr, 0, nullptr, 1, &barrier
    );
    if (vkEndCommandBuffer(frame.releaseCommand) != VK_SUCCESS) {
        return;
    }

    const uint64_t doneValue = done.value;
    const uint64_t reuseValue = frame.reuseValue + 1;
    VkTimelineSemaphoreSubmitInfo timelineInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timelineInfo.waitSemaphoreValueCount = 1;
    timelineInfo.pWaitSemaphoreValues = &doneValue;
    timelineInfo.signalSemaphoreValueCount = 1;
    timelineInfo.pSignalSemaphoreValues = &reuseValue;
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.pNext = &timelineInfo;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &done.semaphore;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &frame.releaseCommand;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &frame.reuseSemaphore;

    if (synchronizedQueueSubmit(impl_->graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS) {
        frame.reuseValue = reuseValue;
        frame.borrowedGeneration = 0;
    }
}

} // namespace heisenberg::renderer
