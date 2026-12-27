#pragma once

#include <mutex>
#include <atomic>
#include <volk.h>

namespace heisenberg::renderer {
// Vulkan queue calls require external host synchronization. The same lock is
// also supplied to every libplacebo import, so independent preview/export GPU
// contexts cannot submit concurrently to the shared VkQueue. Do not hold this
// lock around pl_gpu_finish/renderer calls: placebo may submit on another thread.
struct QueueAccess {
    std::recursive_mutex mutex;
    std::atomic<bool> lost{};
    PFN_vkQueueSubmit submit{};
    PFN_vkQueueWaitIdle idle{};
};
QueueAccess& queueAccess(VkQueue);
VkResult synchronizedDeviceWaitIdle(VkDevice device);
inline void lockVulkanQueue(void* ctx, uint32_t, uint32_t) {
    static_cast<QueueAccess*>(ctx)->mutex.lock();
}
inline void unlockVulkanQueue(void* ctx, uint32_t, uint32_t) {
    static_cast<QueueAccess*>(ctx)->mutex.unlock();
}
inline VkResult synchronizedQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                        VkFence fence) {
    auto& access = queueAccess(queue);
    std::lock_guard lock(access.mutex);
    if (access.lost) return VK_ERROR_DEVICE_LOST;
    return access.submit(queue, count, submits, fence);
}
inline VkResult synchronizedQueueWaitIdle(VkQueue queue) {
    auto& access = queueAccess(queue);
    std::lock_guard lock(access.mutex);
    return access.idle(queue);
}
} // namespace heisenberg::renderer
