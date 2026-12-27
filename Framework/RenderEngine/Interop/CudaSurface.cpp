#include "NativeSurface.hpp"

#include <ffnvcodec/dynlink_cuda.h>
extern "C" {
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

struct Mapping final : Slot {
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

    void share(uint64_t bytes) {
        auto exportHandle = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
            vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR")
        );
        if (!exportHandle) {
            throw std::runtime_error("Missing Win32 external memory extension");
        }
        VkMemoryGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
        info.memory = bufferMemory.handle;
        info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        HANDLE handle{};
        check(exportHandle(device, &info, &handle), "Export NV12 NT handle");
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
        desc.size = bufferMemory.size;
        desc.flags = 1; // CUDA_EXTERNAL_MEMORY_DEDICATED
        cudaCheck(cuda->importMemory(&memory, &desc), "cuImportExternalMemory");
        CUDA_EXTERNAL_MEMORY_BUFFER_DESC range{};
        range.size = bytes;
        cudaCheck(cuda->map(&ptr, memory, &range), "cuExternalMemoryGetMappedBuffer");
    }

    void attach(AVFrame& frame, int pitch) override {
        frame.data[0] = reinterpret_cast<uint8_t*>(ptr);
        frame.data[1] = reinterpret_cast<uint8_t*>(ptr + uint64_t(pitch) * frame.height);
        frame.linesize[0] = frame.linesize[1] = pitch;
    }
};

struct CudaBackend final : Backend {
    std::shared_ptr<Cuda> driver = std::make_shared<Cuda>();
    std::shared_ptr<VulkanContext> vk;
    uint64_t adapter{};

    std::shared_ptr<Slot> create(uint32_t pitch, uint32_t height) override {
        auto slot = std::make_shared<Mapping>();
        slot->cuda = driver;
        const uint64_t bytes = uint64_t(pitch) * height * 3 / 2;
        slot->allocate(vk, adapter, bytes, true);
        slot->share(bytes);
        return slot;
    }
};
} // namespace

std::unique_ptr<Backend>
openCuda(AVCodecContext& codec, std::shared_ptr<VulkanContext> vk, uint64_t adapter) {
    auto backend = std::make_unique<CudaBackend>();
    backend->adapter = adapter;
    backend->vk = std::move(vk);
    backend->driver->open(adapter);
    codec.hw_device_ctx = av_buffer_ref(backend->driver->device);
    if (!codec.hw_device_ctx) {
        throw std::bad_alloc();
    }
    codec.pix_fmt = AV_PIX_FMT_CUDA;
    return backend;
}
} // namespace heisenberg::renderer::interop
