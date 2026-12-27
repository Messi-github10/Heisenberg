#pragma once

#include "BufferDescriptor.hpp"
#include "TextureDescriptor.hpp"
#include "CallbackHandler.hpp"
#include "Synchronization.hpp"

#include <map>
#include <optional>
#include <string>
#include <variant>

namespace heisenberg::resource::gpu {
namespace hw = heisenberg::RenderHardwareInterface;

struct UploadedTexture {
    hw::Texture texture;
    hw::Completion completion;
};

// Commands are recorded on the backend's producer thread only.
class IResourceBackend {
  public:
    virtual ~IResourceBackend() = default;
    virtual hw::Buffer createBuffer(hw::BufferDescriptor, std::string) = 0;
    virtual hw::Texture createTexture(hw::TextureDescriptor, std::string) = 0;
    virtual void destroy(hw::ResourceId) = 0;
    virtual void upload(hw::Upload) = 0;
    virtual UploadedTexture
        uploadTexture(hw::TextureDescriptor, std::string, std::shared_ptr<const hw::Bytes>) = 0;
    virtual uint64_t bufferAlignment(hw::Usage) const = 0;
    virtual hw::Completion submit(hw::CallbackHandler = {}) = 0;
    virtual bool idle() const = 0;
    virtual size_t remaining() const = 0;
    virtual uint64_t recording() const = 0;
    virtual bool valid(hw::ResourceId) const = 0;
    virtual bool pinned(hw::ResourceId) const = 0;
    virtual std::shared_ptr<const bool> cancellationFlag() = 0;

  private:
    friend class PoolRegistry;
    std::shared_ptr<void> registration_;
};
} // namespace heisenberg::resource::gpu
