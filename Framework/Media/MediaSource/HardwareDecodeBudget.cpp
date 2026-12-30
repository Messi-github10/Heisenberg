#include "HardwareDecodeBudget.hpp"

#include <Utiles/Logger/Logger.hpp>

#include <array>
#include <algorithm>

#include <Resources/ResourceSystem.hpp>

#include <mutex>
#include <new>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
}

namespace heisenberg::media_source {
namespace {
std::mutex mutex;
HardwareDecodeBudget::Usage used;
constexpr unsigned maxSlices = 64;

struct Reservation {
    uint64_t bytes = 0;
    resource::Allocation charge, slotsCharge;
    std::array<unsigned, maxSlices> references{};
    unsigned outstanding = 0;
};

struct Surface {
    Reservation* pool;
    unsigned slice;
    AVBufferRef* owner;
};

void releasePool(AVHWFramesContext* frames) {
    auto* reservation = static_cast<Reservation*>(frames->user_opaque);
    std::lock_guard lock(mutex);
    used.reservedBytes -= reservation->bytes;
    --used.pools;
    delete reservation;
}

void releaseSurface(void*, uint8_t* data) {
    auto* surface = reinterpret_cast<Surface*>(data);
    {
        std::lock_guard lock(mutex);
        if (--surface->pool->references[surface->slice] == 0) {
            --surface->pool->outstanding;
            --used.surfaces;
        }
    }
    av_buffer_unref(&surface->owner);
    delete surface;
}
} // namespace

HardwareDecodeBudget::Usage HardwareDecodeBudget::usage() {
    std::lock_guard lock(mutex);
    return used;
}

bool HardwareDecodeBudget::reserve(AVHWFramesContext& pool, uint64_t byteLimit, uint64_t adapter) {
    if (pool.width <= 0 || pool.height <= 0 || pool.width > 16384 || pool.height > 16384 ||
        pool.initial_pool_size <= 0 || pool.initial_pool_size > maxSlices || pool.free || pool.user_opaque) {
        return false;
    }
    // Conservative row alignment for admission. Driver allocation may differ.
    const uint64_t row = (pool.width * (pool.sw_format == AV_PIX_FMT_P010 ? 2 : 1) + 255) & ~255;
    const uint64_t slice = row * ((pool.height + 31) & ~31) * 3 / 2;
    resource::Domain gpu{resource::Kind::Local, adapter};
    resource::Domain slotsDomain{resource::Kind::DecodeSlots, adapter};
    auto& resources = resource::applicationResources();
    const auto reserved = usage().reservedBytes;
    auto accounts = resources.snapshot().accounts;
    uint64_t available = byteLimit - std::min(byteLimit, reserved);
    if (accounts.contains(gpu)) {
        available = std::min(available, accounts.at(gpu).headroom());
    }
    // Keep room for a second 8K array during media switches. FFmpeg's
    // reference requirements always take precedence over our retention target.
    const uint64_t target = uint64_t(pool.width) * pool.height >= 7680ull * 4320 ? 16 : 48;
    const auto minimum = static_cast<uint64_t>(pool.initial_pool_size);
    auto count = std::min({std::max(minimum, target), available / slice, (uint64_t{3} << 30) / slice});
    if (accounts.contains(slotsDomain)) {
        count = std::min(count, accounts.at(slotsDomain).headroom());
    }
    if (count < minimum) {
        return false;
    }
    const auto bytes = slice * count;
    auto room = resources.reserve({{gpu, bytes}, {slotsDomain, count}}, {"D3D11VA"});
    if (!room) {
        return false;
    }
    auto charge = room.value.commit(gpu, bytes);
    auto surfaces = room.value.commit(slotsDomain, count);
    std::lock_guard lock(mutex);
    if (used.pools >= 8 || used.reservedBytes + bytes > byteLimit) {
        LOG_WARN(
            "HardwareDecodeBudget: rejected {}x{} {}surface pool ({} bytes; limit {} bytes, pools {}, reserved {} bytes)",
            pool.width, pool.height, count, bytes, byteLimit, used.pools, used.reservedBytes
        );
        return false;
    }
    auto* ticket = new (std::nothrow) Reservation{bytes, std::move(charge), std::move(surfaces)};
    if (!ticket) {
        return false;
    }
    ++used.pools;
    used.reservedBytes += bytes;
    pool.initial_pool_size = static_cast<int>(count);
    pool.user_opaque = ticket;
    pool.free = releasePool;
    return true;
}

bool HardwareDecodeBudget::retain(AVFrame& frame) {
    auto* frames = reinterpret_cast<AVHWFramesContext*>(frame.hw_frames_ctx->data);
    auto* pool = static_cast<Reservation*>(frames->user_opaque);
    const auto slice = reinterpret_cast<uintptr_t>(frame.data[1]);
    if (frames->free != releasePool || !pool || slice >= maxSlices) {
        return false;
    }
    // An extra refcounted buffer follows av_frame_clone. Keep at least half
    // the pool available for reference pictures, reorder and decoder progress.
    for (auto& buffer : frame.buf) {
        if (buffer) {
            continue;
        }
        std::lock_guard lock(mutex);
        if (!pool->references[slice] && pool->outstanding >= frames->initial_pool_size / 2) {
            return false;
        }
        auto* token = new (std::nothrow) Surface{pool, static_cast<unsigned>(slice)};
        if (!token) {
            return false;
        }
        token->owner = av_buffer_ref(frame.hw_frames_ctx);
        if (!token->owner) {
            delete token;
            return false;
        }
        buffer = av_buffer_create(
            reinterpret_cast<uint8_t*>(token), sizeof(Surface), releaseSurface, nullptr,
            AV_BUFFER_FLAG_READONLY
        );
        if (!buffer) {
            av_buffer_unref(&token->owner);
            delete token;
            return false;
        }
        if (pool->references[slice]++ == 0) {
            ++pool->outstanding;
            ++used.surfaces;
        }
        return true;
    }
    return false;
}

} // namespace heisenberg::media_source
