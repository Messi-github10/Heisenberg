#pragma once

#include <RenderEngine/RenderHardwareInterface/Driver/DriverFactory.hpp>
#include <Resources/Interface/IResourceBackend.hpp>
#include <Execution/ThreadManager/ThreadManager.hpp>

namespace heisenberg::RenderHardwareInterface {

// Single producer. The application owner starts the driver, then hands the
// API to the render thread. Stop recording before ThreadManager shutdown.
class DriverApi : public resource::gpu::IResourceBackend {
  public:
    DriverApi(ThreadManager& manager, uint64_t instance, DriverConfig config = {});
    // Split startup for an externally managed driver entry. Wait before recording.
    explicit DriverApi(DriverConfig config);
    ThreadEntry entry();
    void waitReady();
    ~DriverApi() override;
    resource::gpu::UploadedTexture
        uploadTexture(TextureDescriptor, std::string, std::shared_ptr<const Bytes>) override;
    uint64_t bufferAlignment(Usage) const override;
    DriverApi(const DriverApi&) = delete;
    DriverApi& operator=(const DriverApi&) = delete;

#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)                                                        \
    const result& name() const {                                                                             \
        return name##_;                                                                                      \
    }
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) handle name(type args, std::string label = {});
#define RENDER_HARDWARE_INTERFACE_OP(name, type) void name(type args);
#include "DriverAPI.inc"
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

    template <Kind K> void destroy(Handle<K> handle) {
        destroy(handle.id());
    }

    Completion submit(CallbackHandler callback = {});
    void cancel();
    void close();

    // Producer-side observers can distinguish rollback from normal submission,
    // even after later batches have been recorded.
    std::shared_ptr<const bool> cancellationFlag() {
        if (!cancelled_) {
            cancelled_ = std::make_shared<bool>(false);
        }
        return cancelled_;
    }

    uint64_t recording() const {
        return recording_;
    }

    bool valid(ResourceId id) const {
        return handles_ && handles_->valid(id);
    }

    bool pinned(ResourceId id) const {
        return handles_ && handles_->pinned(id);
    }

    std::shared_ptr<const HandleAllocator> resources() const {
        return handles_;
    }

    bool idle() const {
        return stream_.empty();
    }

    size_t remaining() const {
        return capacity_ - stream_.size();
    }

    HandleDebug debug() const {
        return handles_ ? handles_->debug() : HandleDebug{};
    }

  private:
    void validate(const ViewDescriptor&);
    void validate(const PipelineState&);
    void validate(const Dispatch&);
    void validate(const PixelBufferDescriptor&);
    void validate(const CopyBuffer&);
    void validate(const CopyTexture&);
    void validate(const Readback&);
    void validate(const Upload&);
    void validate(const Barrier&);
    void validate(const ResourceId&);

    template <class T> void validate(const T&) {}

    void requireSpace();
    DriverCapabilities capabilities_;
    using Startup = std::pair<DriverCapabilities, std::shared_ptr<HandleAllocator>>;
    DriverConfig config_;
    std::future<Startup> ready_;
    std::shared_ptr<HandleAllocator> handles_;
    std::shared_ptr<CommandBufferQueue> queue_;
    CommandStream stream_;
    size_t capacity_;
    uint64_t recording_ = 1;
    std::shared_ptr<bool> cancelled_;
    bool closed_ = false;
};

} // namespace heisenberg::RenderHardwareInterface
