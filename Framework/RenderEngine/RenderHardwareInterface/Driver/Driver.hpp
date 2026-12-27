#pragma once

#include <RenderEngine/RenderHardwareInterface/Dispatcher/Dispatcher.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverCapabilities.hpp>
#include <RenderEngine/RenderHardwareInterface/Handle/HandleAllocator.hpp>

namespace heisenberg::RenderHardwareInterface {

class Driver {
  public:
    virtual ~Driver() = default;
    virtual const Dispatcher& dispatcher() const = 0;
    virtual void begin(uint64_t point) = 0;
    virtual void submitBatch() = 0;
    // Return after GPU completion, including readback visibility.
    virtual void finish() = 0;

    HandleAllocator& handles() {
        return *handles_;
    }

    std::shared_ptr<HandleAllocator> allocator() const {
        return handles_;
    }

#define RENDER_HARDWARE_INTERFACE_QUERY(name, result) virtual result name() const = 0;
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) virtual void name(handle, const type&) = 0;
#define RENDER_HARDWARE_INTERFACE_OP(name, type) virtual void name(const type&) = 0;
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

  protected:
    // Used only when replaying a type-erased, previously validated destruction.
    template <class H> static H restore(ResourceId id) {
        return H(id);
    }

  private:
    std::shared_ptr<HandleAllocator> handles_ = std::make_shared<HandleAllocator>();
};

} // namespace heisenberg::RenderHardwareInterface
