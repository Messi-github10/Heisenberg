#pragma once

#include "CommandStorage.hpp"

#include <Resources/Lifetime/ResourcePointer.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/ResourceInfo.hpp>

namespace heisenberg::RenderCommandSystem {

using ResourceReference = resource::gpu::ResourcePointer<const hw::ResourceInfo>;

class CommandList {
  public:
    enum class State { Recording, Sealed, Executed, Cancelled };
    CommandList() = default;
    CommandList(const CommandList&) = delete;
    CommandList& operator=(const CommandList&) = delete;
    CommandList(CommandList&&) noexcept = default;
    CommandList& operator=(CommandList&&) noexcept = default;

    State state() const {
        return state_;
    }

    size_t size() const {
        return storage_.commands().size();
    }

    const CommandStorage& storage() const;
    void seal();
    void cancel();
    void reset();

  private:
    friend class CommandBuilder;
    friend class CommandExecutor;
    void requireRecording() const;
    void append(
        RenderCommand,
        std::span<const ResourceReference>,
        std::span<const hw::Descriptor> = {},
        std::span<const std::byte> = {}
    );
    void executed();
    CommandStorage storage_;
    std::vector<ResourceReference> references_;
    State state_ = State::Recording;
};

} // namespace heisenberg::RenderCommandSystem
