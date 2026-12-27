#pragma once

#include <RenderEngine/RenderCommandSystem/CommandList/CommandList.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverCapabilities.hpp>
#include <RenderEngine/RenderHardwareInterface/Handle/HandleAllocator.hpp>

#include <optional>
#include <stdexcept>

namespace heisenberg::RenderCommandSystem {

class CommandError : public std::invalid_argument {
  public:
    CommandError(size_t index, std::string field, std::string message, std::optional<uint32_t> slot = {});
    size_t index;
    std::string field;
    std::optional<uint32_t> slot;
};

// One validation transaction per command. Pins are committed only on success.
class CommandValidator {
  public:
    CommandValidator(size_t index, const hw::HandleAllocator& handles, const hw::DriverCapabilities& caps)
        : index_(index), handles_(handles), caps_(caps) {}

    hw::Groups dispatch(hw::Pipeline, hw::Extent, std::span<const hw::Descriptor>, size_t parameterBytes);
    void copy(const CopyCommand&);
    [[noreturn]] void draw(const DrawCommand&);

    std::span<const ResourceReference> references() const {
        return refs_;
    }

  private:
    const hw::ResourceInfo& pin(hw::ResourceId, const char* field, std::optional<uint32_t> slot = {});
    void buffer(hw::BufferRange, hw::Usage, const char* field, std::optional<uint32_t> slot = {});
    void binding(const hw::Descriptor&, hw::BindingType);
    size_t index_;
    const hw::HandleAllocator& handles_;
    const hw::DriverCapabilities& caps_;
    std::vector<ResourceReference> refs_;
};

} // namespace heisenberg::RenderCommandSystem
