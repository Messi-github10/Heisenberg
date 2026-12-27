#include "PooledFrame.hpp"

#include <Resources/ResourceSystem.hpp>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
}

namespace heisenberg {
namespace {
struct Planes {
    resource::CpuBuffer block;
    resource::Allocation slot;
};
} // namespace

bool allocatePooledFrame(AVFrame& frame, std::string task, bool encoder) {
    constexpr int alignment = 64;
    auto format = static_cast<AVPixelFormat>(frame.format);
    auto bytes = av_image_get_buffer_size(format, frame.width, frame.height, alignment);
    if (bytes <= 0 || frame.buf[0]) {
        return false;
    }
    auto& resources = resource::applicationResources();
    auto pin = std::make_unique<Planes>();
    if (encoder) {
        resource::Domain domain{resource::Kind::EncodeSlots};
        auto ticket = resources.reserve({{domain, 1}}, {task});
        if (!ticket) {
            return false;
        }
        pin->slot = ticket.value.commit(domain, 1);
    }
    auto room = resources.borrowCpu({size_t(bytes), alignment, 64}, {std::move(task)});
    if (!room) {
        return false;
    }
    pin->block = std::move(room.value);
    auto* data = reinterpret_cast<uint8_t*>(pin->block.writable().data());
    auto* buffer = av_buffer_create(
        data, bytes, [](void* ptr, uint8_t*) { delete static_cast<Planes*>(ptr); }, pin.get(), 0
    );
    if (!buffer) {
        return false;
    }
    pin.release();
    frame.buf[0] = buffer;
    return av_image_fill_arrays(
               frame.data, frame.linesize, data, format, frame.width, frame.height, alignment
           ) >= 0;
}
} // namespace heisenberg
