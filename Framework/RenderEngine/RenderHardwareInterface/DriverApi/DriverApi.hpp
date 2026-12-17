#pragma once
#include "../Driver/DriverFactory.hpp"
#include <ThreadSystem/ThreadManager/ThreadManager.hpp>

namespace heisenberg::RenderHardwareInterface {

// Single producer. The application owner starts the driver, then hands the
// API to the render thread. Stop recording before ThreadManager shutdown.
class DriverApi {
public:
    DriverApi(ThreadManager& manager, uint64_t instance, DriverConfig config = {});
    ~DriverApi();
    DriverApi(const DriverApi&) = delete;
    DriverApi& operator=(const DriverApi&) = delete;

#define RENDER_HARDWARE_INTERFACE_QUERY(name, result) const result& name() const { return name##_; }
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) handle name(type args, std::string label = {});
#define RENDER_HARDWARE_INTERFACE_OP(name, type) void name(type args);
#include "DriverAPI.inc"
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP
    template<Kind K> void destroy(Handle<K> handle) { destroy(handle.id()); }
    Completion submit(CallbackHandler callback = {});
    void cancel();
    void close();
    HandleDebug debug() const { return handles_->debug(); }

private:
    void validate(const ViewDescriptor&);
    void validate(const PipelineState&);
    void validate(const Dispatch&);
    void validate(const PixelBufferDescriptor&);
    void validate(const CopyBuffer&);
    void validate(const Readback&);
    void validate(const Upload&);
    void validate(const Barrier&);
    void validate(const ResourceId&);
    template<class T> void validate(const T&) {}
    void requireSpace();
    DriverCapabilities capabilities_;
    std::shared_ptr<HandleAllocator> handles_;
    std::shared_ptr<CommandBufferQueue> queue_;
    CommandStream stream_;
    size_t capacity_;
    bool closed_ = false;
};

} // namespace heisenberg::RenderHardwareInterface
