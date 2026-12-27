#include "VulkanDriver.hpp"

#include <Resources/ResourceSystem.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/CopyLayout.hpp>
#include <RenderEngine/RenderHardwareInterface/Dispatcher/CommandStreamDispatcher.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

#include <algorithm>

namespace heisenberg::RenderHardwareInterface {

std::unique_ptr<DriverBase> createBackendDriver(bool validation) {
    auto device = resource::applicationResources().videoDevice(resource::Api::Vulkan, validation);
    auto native = device.value.context<renderer::VulkanContext>();
    if (!native) {
        throw std::runtime_error("Vulkan device unavailable: " + device.detail);
    }
    auto& ctx = *native;
    auto gpu = ctx.physicalDevice();
    auto family = ctx.graphicsQueueFamily();
    auto families = gpu.getQueueFamilyProperties();
    require(
        ctx.device() && ctx.graphicsQueue() && family < families.size() &&
            bool(families[family].queueFlags & vk::QueueFlagBits::eCompute),
        "RenderHardwareInterface requires compute on the shared graphics queue"
    );
    auto* features = ctx.enabledDeviceFeatures();
    bool timeline = false;
    for (auto* next = reinterpret_cast<const VkBaseInStructure*>(features->pNext); next; next = next->pNext) {
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
            timeline = reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(next)->timelineSemaphore;
        }
    }
    require(timeline, "RenderHardwareInterface requires timeline semaphores");
    return std::make_unique<VulkanDriver>(
        std::move(device.value), ctx.allocator(), gpu, ctx.device(), ctx.graphicsQueue(), family
    );
}

VulkanDriver::VulkanDriver(
    resource::DeviceLease lease,
    MemoryAllocator& allocator,
    VkPhysicalDevice gpu,
    VkDevice device,
    VkQueue queue,
    uint32_t family
)
    : lease_(std::move(lease)), gpu_(gpu), device_(device), family_(family), allocator_(allocator),
      commands_(device, queue, family), resources_([this](ResourceId id) { handles().recycle(id); }) {}

VulkanDriver::~VulkanDriver() {
    // A provider's release command can still reference our timeline after
    // the last RenderHardwareInterface batch has completed.
    if (commands_.submitted || exportedTimeline_) {
        renderer::synchronizedQueueWaitIdle(commands_.queue);
    }
}

void VulkanDriver::abortBatch() noexcept {
    if (commands_.submitted) {
        renderer::synchronizedQueueWaitIdle(commands_.queue);
        commands_.submitted = 0;
        gpuFinished_ = true;
    }
    vkResetCommandPool(device_, commands_.pool, 0);
    readbacks_.clear();
    resources_.abortAfterIdle();
    for (auto& lease : borrowed_) {
        try {
            if (gpuFinished_) {
                exportedTimeline_ = true;
                lease->release({commands_.sync.timeline, point_});
            } else {
                lease->release();
            }
        } catch (...) {
        }
    }
    borrowed_.clear();
}

const Dispatcher& VulkanDriver::dispatcher() const {
    return makeDispatcher<VulkanDriver>();
}

DriverCapabilities VulkanDriver::capabilities() const {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu_, &props);
    const auto& limits = props.limits;
    const auto& groups = limits.maxComputeWorkGroupCount;
    DriverCapabilities caps{
        props.deviceName,
        true,
        limits.maxImageDimension2D,
        limits.maxImageDimension3D,
        {groups[0], groups[1], groups[2]}
    };
    for (auto format :
         {Format::R8, Format::RGBA8, Format::BGRA8, Format::RGBA16F, Format::RGBA32F, Format::R32F}) {
        VkFormatProperties support{};
        vkGetPhysicalDeviceFormatProperties(gpu_, nativeFormat(format), &support);
        auto flags = support.optimalTilingFeatures;
        Usage usage{};
        if (flags & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) {
            usage = usage | Usage::Sampled;
        }
        if (flags & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) {
            usage = usage | Usage::Storage;
        }
        if (flags & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) {
            usage = usage | Usage::CopySrc;
        }
        if (flags & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) {
            usage = usage | Usage::CopyDst;
        }
        caps.formats.push_back(
            {format, usage, bool(flags & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)}
        );
    }
    auto& local = limits.maxComputeWorkGroupSize;
    caps.maxLocalSize = {local[0], local[1], local[2]};
    caps.maxInvocations = limits.maxComputeWorkGroupInvocations;
    caps.maxPushConstantBytes = limits.maxPushConstantsSize;
    caps.maxUniformRange = limits.maxUniformBufferRange;
    caps.maxStorageRange = limits.maxStorageBufferRange;
    caps.readStats = allocator_.statsReader();
    caps.uniformAlignment = limits.minUniformBufferOffsetAlignment;
    caps.storageAlignment = limits.minStorageBufferOffsetAlignment;
    return caps;
}

void VulkanDriver::begin(uint64_t point) {
    require(bool(lease_), "Device lost");
    boundPipeline_ = {};
    gpuFinished_ = false;
    point_ = point;
    commands_.begin();
    descriptors_.begin();
    uploadIndex_ = 0;
    VulkanSync::barrier(commands_.cmd);
}

void VulkanDriver::submitBatch() {
    // A borrowed image and all of its views must be closed in the borrowing batch.
    for (auto id : borrowedIds_) {
        require(!resources_.contains(id), "Borrowed image or view escaped its batch");
    }
    borrowedIds_.clear();
    for (const auto& lease : borrowed_) {
        VulkanSync::transition(
            commands_.cmd, lease->image.image, 1, VK_IMAGE_LAYOUT_GENERAL, lease->returnLayout
        );
    }
    require(bool(lease_), "Device lost");
    commands_.submit(point_);
    resources_.submitted(point_);
    for (auto& lease : borrowed_) {
        lease->tracking.submitted(point_);
    }
}

void VulkanDriver::finish() {
    commands_.sync.wait(point_);
    commands_.submitted = 0;
    gpuFinished_ = true;
    for (auto& read : readbacks_) {
        read();
    }
    readbacks_.clear();
    resources_.collect(commands_.sync.completed());
    for (auto& lease : borrowed_) {
        exportedTimeline_ = true;
        lease->release({commands_.sync.timeline, point_});
    }
    borrowed_.clear();
}

void VulkanDriver::createBuffer(Buffer id, const BufferDescriptor& d) {
    resources_.add(id, std::make_shared<VulkanBuffer>(allocator_, d));
}

void VulkanDriver::createTexture(Texture id, const TextureDescriptor& d) {
    auto t = std::make_shared<VulkanTexture>();
    t->allocate(allocator_, gpu_, d);
    VulkanSync::transition(
        commands_.cmd, t->image, d.levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL
    );
    resources_.add(id, t);
}

void VulkanDriver::importImage(Texture id, const ExternalImage& external) {
    auto texture = acquireImage(commands_, family_, external);
    borrowedIds_.push_back(id.id());
    borrowed_.push_back(std::static_pointer_cast<VulkanImageLease>(texture->lease));
    resources_.add(id, texture);
}

void VulkanDriver::createView(View id, const ViewDescriptor& d) {
    auto texture = resources_.get<VulkanTexture>(d.texture);
    if (texture->lease) {
        borrowedIds_.push_back(id.id());
    }
    resources_.add(id, std::make_shared<VulkanView>(device_, texture, d));
}

void VulkanDriver::createSampler(Sampler id, const SamplerDescriptor& d) {
    resources_.add(id, samplers_.get(device_, d));
}

void VulkanDriver::createProgram(Program id, const ProgramDescriptor& d) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu_, &props);
    require(
        d.pushConstantBytes % 4 == 0 && d.pushConstantBytes <= props.limits.maxPushConstantsSize,
        "Invalid push constant range"
    );
    auto program = std::make_shared<VulkanProgram>(device_);
    program->create(d);
    resources_.add(id, program);
}

void VulkanDriver::createPipeline(Pipeline id, const PipelineState& d) {
    resources_.add(id, pipelines_.get(d, resources_.get<VulkanProgram>(d.program)));
}

void VulkanDriver::upload(const Upload& u) {
    auto dst = resources_.get<VulkanBuffer>(u.target);
    require(bool(u.data), "Missing upload data");
    auto size = u.data->size();
    dst->check(Usage::CopyDst, u.offset, size);
    std::shared_ptr<VulkanBuffer> src;
    if (has(dst->desc.usage, Usage::Uniform) && size <= 65536) {
        if (uploadIndex_ == uploadSlots_.size()) {
            uploadSlots_.emplace_back();
        }
        auto& slot = uploadSlots_[uploadIndex_++];
        if (!slot || slot->desc.size < size) {
            slot = std::make_shared<VulkanBuffer>(allocator_, BufferDescriptor{size, Usage::CopySrc}, true);
        }
        src = slot;
    } else {
        src = std::make_shared<VulkanBuffer>(allocator_, BufferDescriptor{size, Usage::CopySrc}, true);
        resources_.retain(src);
    }
    allocator_.write(src->memory, u.data->data(), size);
    VkBufferCopy copy{0, u.offset, size};
    VulkanSync::barrier(commands_.cmd);
    vkCmdCopyBuffer(commands_.cmd, src->buffer, dst->buffer, 1, &copy);
}

void VulkanDriver::readback(const Readback& r) {
    auto src = resources_.get<VulkanBuffer>(r.source);
    require(bool(r.data), "Missing readback storage");
    src->check(Usage::CopySrc, r.offset, r.size);
    auto dst = std::make_shared<VulkanBuffer>(allocator_, BufferDescriptor{r.size, Usage::CopyDst}, true);
    readbacks_.push_back([this, dst, r] {
        r.data->resize(r.size);
        allocator_.read(dst->memory, r.data->data(), r.size);
    });
    VkBufferCopy copy{r.offset, 0, r.size};
    VulkanSync::barrier(commands_.cmd);
    vkCmdCopyBuffer(commands_.cmd, src->buffer, dst->buffer, 1, &copy);
}

void VulkanDriver::copyBuffer(const CopyBuffer& c) {
    auto src = resources_.get<VulkanBuffer>(c.source);
    auto dst = resources_.get<VulkanBuffer>(c.target);
    src->check(Usage::CopySrc, c.srcOffset, c.size);
    dst->check(Usage::CopyDst, c.dstOffset, c.size);
    require(
        src != dst || c.srcOffset + c.size <= c.dstOffset || c.dstOffset + c.size <= c.srcOffset,
        "Overlapping copy"
    );
    VkBufferCopy copy{c.srcOffset, c.dstOffset, c.size};
    VulkanSync::barrier(commands_.cmd);
    vkCmdCopyBuffer(commands_.cmd, src->buffer, dst->buffer, 1, &copy);
}

void VulkanDriver::copyTexture(const CopyTexture& c) {
    auto src = resources_.get<VulkanTexture>(c.source);
    auto dst = resources_.get<VulkanTexture>(c.target);
    validateTextureCopy(c, src->desc, dst->desc);
    const auto& [extent, from, level] = c.sourceRegion;
    const auto& to = c.targetOffset;
    VkImageCopy copy{
        {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
        {int32_t(from.x), int32_t(from.y), int32_t(from.z)},
        {VK_IMAGE_ASPECT_COLOR_BIT, c.targetMip, 0, 1},
        {int32_t(to.x), int32_t(to.y), int32_t(to.z)},
        {extent.width, extent.height, extent.depth}
    };
    VulkanSync::barrier(commands_.cmd);
    vkCmdCopyImage(
        commands_.cmd, src->image, VK_IMAGE_LAYOUT_GENERAL, dst->image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy
    );
}

void VulkanDriver::pixels(const PixelBufferDescriptor& p, bool upload) {
    auto t = resources_.get<VulkanTexture>(p.texture);
    auto b = resources_.get<VulkanBuffer>(p.buffer);
    auto copy = t->region(p, *b, upload);
    VulkanSync::barrier(commands_.cmd);
    if (upload) {
        vkCmdCopyBufferToImage(commands_.cmd, b->buffer, t->image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    } else {
        vkCmdCopyImageToBuffer(commands_.cmd, t->image, VK_IMAGE_LAYOUT_GENERAL, b->buffer, 1, &copy);
    }
}

void VulkanDriver::copyToTexture(const PixelBufferDescriptor& p) {
    pixels(p, true);
}

void VulkanDriver::copyToBuffer(const PixelBufferDescriptor& p) {
    pixels(p, false);
}

void VulkanDriver::dispatch(const Dispatch& d) {
    auto [x, y, z] = d.groups;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu_, &props);
    const auto& limit = props.limits.maxComputeWorkGroupCount;
    require(x && y && z && x <= limit[0] && y <= limit[1] && z <= limit[2], "Invalid workgroup counts");
    auto pipeline = resources_.get<VulkanPipeline>(d.pipeline);
    require(d.pushConstants.size() == pipeline->program->pushConstantBytes, "Push constant size mismatch");
    if (d.reuseBindings) {
        require(boundPipeline_ == d.pipeline && d.descriptors.empty(), "No compatible previous dispatch");
    } else {
        descriptors_.bind(commands_.cmd, resources_, d, gpu_);
        boundPipeline_ = d.pipeline;
    }
    if (!d.pushConstants.empty()) {
        vkCmdPushConstants(
            commands_.cmd, pipeline->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
            pipeline->program->pushConstantBytes, d.pushConstants.data()
        );
    }
    VulkanSync::barrier(commands_.cmd);
    vkCmdDispatch(commands_.cmd, x, y, z);
}

void VulkanDriver::barrier(const Barrier& b) {
    require(
        b.resource.kind == Kind::Buffer || b.resource.kind == Kind::Texture, "Expected buffer or texture"
    );
    if (b.alias) {
        return VulkanSync::barrier(commands_.cmd);
    }
    auto count = [&](uint64_t size) {
        require(
            b.offset < size && b.count && (b.count == UINT64_MAX || b.count <= size - b.offset),
            "Invalid barrier range"
        );
        return b.count == UINT64_MAX ? size - b.offset : b.count;
    };
    auto fill = [&](auto& barrier) {
        barrier.srcAccessMask = VulkanSync::access(b.before);
        barrier.dstAccessMask = VulkanSync::access(b.after);
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    };
    constexpr auto stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (b.resource.kind == Kind::Buffer) {
        auto buffer = resources_.get<VulkanBuffer>(restore<Buffer>(b.resource));
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        fill(barrier);
        barrier.buffer = buffer->buffer;
        barrier.offset = b.offset;
        barrier.size = count(buffer->desc.size);
        vkCmdPipelineBarrier(commands_.cmd, stages, stages, 0, 0, nullptr, 1, &barrier, 0, nullptr);
    } else {
        auto image = resources_.get<VulkanTexture>(restore<Texture>(b.resource));
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        fill(barrier);
        barrier.image = image->image;
        barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.subresourceRange = {
            VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(b.offset), uint32_t(count(image->desc.levels)), 0, 1
        };
        vkCmdPipelineBarrier(commands_.cmd, stages, stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
}

void VulkanDriver::destroy(const ResourceId& id) {
    require(bool(lease_), "Device lost");
    boundPipeline_ = {};
    resources_.retire(id, point_);
}

} // namespace heisenberg::RenderHardwareInterface
