#include "CircularBuffer.hpp"

#include <stdexcept>
#include <algorithm>

namespace heisenberg::RenderHardwareInterface {

CircularBuffer::CircularBuffer(size_t capacity) : slots_(capacity) {
    if (!capacity) {
        throw std::invalid_argument("Zero RenderHardwareInterface queue capacity");
    }
}

CommandRange CircularBuffer::append(std::span<Command> commands) {
    CommandRange range{write_, commands.size()};
    for (auto part : split(range)) {
        std::move(commands.begin(), commands.begin() + part.size(), part.begin());
        commands = commands.subspan(part.size());
    }
    write_ = (write_ + range.count) % capacity();
    return range;
}

std::array<std::span<Command>, 2> CircularBuffer::split(CommandRange range) {
    if (range.start >= capacity() || range.count > capacity()) {
        throw std::length_error("Invalid RenderHardwareInterface command range");
    }
    auto slots = std::span(slots_);
    auto tail = std::min(range.count, capacity() - range.start);
    return {slots.subspan(range.start, tail), slots.first(range.count - tail)};
}

} // namespace heisenberg::RenderHardwareInterface
