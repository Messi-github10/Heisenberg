#include <Resources/ResourceBusy.hpp>
#include "Interop/FrameAccess.hpp"

#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImageResource.hpp>
#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace heisenberg::renderer {
using namespace effects;
using namespace heisenberg::vulkan;

namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

void wait(VkDevice device, VulkanSyncPoint point) {
    if (!point.valid()) {
        return;
    }
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &point.semaphore;
    info.pValues = &point.value;
    const auto status = vkWaitSemaphores(device, &info, UINT64_MAX);
    if (status == VK_ERROR_DEVICE_LOST) {
        resource::applicationResources().reportVulkanLoss(status, "rendered frame wait");
    }
    require(status == VK_SUCCESS, "Vulkan timeline wait failed");
}

} // namespace

struct RenderedFrame::Storage {
    std::shared_ptr<VulkanContext> owner = VulkanContext::shared();
    resource::Allocation slot;
    VulkanImageContext context;
    VulkanImageResource resource;
    VkSemaphore completion = VK_NULL_HANDLE;
    VulkanSyncPoint ready;
    mutable std::mutex mutex;
    mutable std::vector<VulkanSyncPoint> consumers;
    int64_t position = 0;
    Metadata metadata;

    explicit Storage(VulkanImageContext ctx) : context(ctx), resource(ctx) {
        resource::Domain domain{resource::Kind::RenderSlots};
        auto ticket = resource::applicationResources().reserve({{domain, 1}}, {"rendered frame"});
        if (ticket.error == resource::Error::WouldBlock) {
            throw resource::ResourceBusy("Render slot limit reached");
        }
        require(bool(ticket), "Cannot reserve render slot");
        slot = ticket.value.commit(domain, 1);
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        info.pNext = &type;
        require(
            vkCreateSemaphore(ctx.device, &info, nullptr, &completion) == VK_SUCCESS,
            "Cannot create frame semaphore"
        );
    }

    ~Storage() {
        try {
            wait(context.device, ready);
            for (auto point : consumers) {
                wait(context.device, point);
            }
        } catch (...) {
            synchronizedDeviceWaitIdle(context.device);
        }
        resource.reset();
        vkDestroySemaphore(context.device, completion, nullptr);
    }
};

RenderedFrame FrameAccess::create(
    const VulkanImageContext& context,
    VkExtent2D extent,
    VkImageUsageFlags usage,
    GraphImageContract contract,
    int64_t position,
    AVRational timeBase
) {
    RenderedFrame frame;
    auto& storage = frame.storage_;
    storage = std::make_shared<RenderedFrame::Storage>(context);
    require(storage->resource.ensure(extent, usage, contract), "Cannot allocate renderer RGBA16F image");
    storage->position = position;
    storage->metadata.timeBase = timeBase;
    return frame;
}

VulkanSyncPoint FrameAccess::completionSignal(const RenderedFrame& frame) {
    return {frame.storage_->completion, 1};
}

void RenderedFrame::publish() {
    storage_->resource.setLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    storage_->ready = FrameAccess::completionSignal(*this);
}

void RenderedFrame::complete() {
    const auto point = FrameAccess::completionSignal(*this);
    VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    signal.semaphore = point.semaphore;
    signal.value = point.value;
    require(vkSignalSemaphore(storage_->context.device, &signal) == VK_SUCCESS, "Cannot signal frame ready");
    publish();
}

RenderedFrame::Metadata& RenderedFrame::metadata() {
    return storage_->metadata;
}

const RenderedFrame::Metadata& RenderedFrame::metadata() const {
    return storage_->metadata;
}

RenderedFrame::operator bool() const {
    return storage_ && storage_->resource.ref().valid();
}

VulkanImageRef FrameAccess::image(const RenderedFrame& frame) {
    const auto& storage_ = frame.storage_;
    return storage_ ? storage_->resource.ref(storage_->ready) : VulkanImageRef{};
}

VulkanImageContext FrameAccess::deviceContext(const RenderedFrame& frame) {
    return frame.storage_->context;
}

RenderedFrame::Extent RenderedFrame::extent() const {
    const auto size = FrameAccess::image(*this).extent;
    return {size.width, size.height};
}

int64_t RenderedFrame::position() const {
    return storage_ ? storage_->position : 0;
}

bool RenderedFrame::encoded() const {
    return storage_ && colorPlan().stage == color::ProcessingStage::OcioOutput;
}

bool RenderedFrame::outputReady() const {
    return storage_ && colorPlan().stage != color::ProcessingStage::Working;
}

const color::TransformPlan& RenderedFrame::colorPlan() const {
    static const color::TransformPlan empty;
    return storage_ ? storage_->metadata.plan : empty;
}

const ColorOutputRequest& RenderedFrame::outputSelectionMetadata() const {
    static const ColorOutputRequest empty;
    return storage_ ? storage_->metadata.outputSelection : empty;
}

void FrameAccess::release(const RenderedFrame& frame, VulkanSyncPoint done) {
    const auto& storage_ = frame.storage_;
    if (!storage_ || !done.valid()) {
        return;
    }
    std::lock_guard lock(storage_->mutex);
    auto& consumers = storage_->consumers;
    const auto found = std::find_if(consumers.begin(), consumers.end(), [&](auto p) {
        return p.semaphore == done.semaphore;
    });
    if (found == consumers.end()) {
        consumers.push_back(done);
    } else {
        found->value = std::max(found->value, done.value);
    }
}

} // namespace heisenberg::renderer
