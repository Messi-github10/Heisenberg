#pragma once

#include <RenderEngine/RenderHardwareInterface/CommandStream/CommandStream.hpp>

#include <array>

namespace heisenberg::RenderHardwareInterface {

struct CommandRange {
    size_t start, count;
};

// Fixed-size variant slots guarantee alignment even across wraparound.
// Producer writes free slots only. One consumer holds a range until release.
class CircularBuffer {
  public:
    explicit CircularBuffer(size_t capacity);

    size_t capacity() const {
        return slots_.size();
    }

    size_t position() const {
        return write_;
    }

    CommandRange append(std::span<Command> commands);
    std::array<std::span<Command>, 2> split(CommandRange range);

  private:
    std::vector<Command> slots_;
    size_t write_ = 0;
};

} // namespace heisenberg::RenderHardwareInterface
