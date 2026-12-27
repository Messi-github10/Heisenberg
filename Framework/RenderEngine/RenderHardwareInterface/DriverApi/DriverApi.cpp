#include "DriverApi.hpp"

namespace heisenberg::RenderHardwareInterface {

DriverApi::DriverApi(ThreadManager& manager, uint64_t instance, DriverConfig config) : DriverApi(config) {
    ThreadKey key{ThreadRole::Driver, instance};
    manager.startThread(key, "RenderHardwareInterface Driver", entry());
    try {
        waitReady();
    } catch (...) {
        manager.stopThread(key);
        throw;
    }
}

DriverApi::DriverApi(DriverConfig config)
    : config_(config), queue_(std::make_shared<CommandBufferQueue>(config.commandCapacity)),
      capacity_(config.commandCapacity) {}

ThreadEntry DriverApi::entry() {
    if (ready_.valid() || handles_ || closed_) {
        throw std::logic_error("Driver already started or closed");
    }
    auto startup = std::make_shared<std::promise<Startup>>();
    ready_ = startup->get_future();
    return {
        [queue = queue_, config = config_, startup](std::stop_token stop) {
            std::unique_ptr<DriverBase> backend;
            try {
                backend = createDriver(config);
                startup->set_value({backend->capabilities(), backend->allocator()});
            } catch (...) {
                startup->set_exception(std::current_exception());
                return;
            }
            std::stop_callback close(stop, [&] { queue->close(); });
            backend->consume(*queue);
        },
        {},
        {}
    };
}

void DriverApi::waitReady() {
    std::tie(capabilities_, handles_) = ready_.get();
}

DriverApi::~DriverApi() {
    close();
}

void DriverApi::requireSpace() {
    if (!handles_ || closed_ || queue_->closed()) {
        throw std::logic_error("RenderHardwareInterface unavailable");
    }
    if (stream_.commands().size() == capacity_) {
        throw std::length_error("Submit RenderHardwareInterface batch first");
    }
}

namespace {
template <class T> const T& describe(const HandleAllocator&, const T& d) {
    return d;
}

TextureDescriptor describe(const HandleAllocator&, const ExternalImage& d) {
    return d.descriptor;
}

ViewInfo describe(const HandleAllocator& handles, const ViewDescriptor& d) {
    auto info = handles.acquire(d.texture.id());
    return {d.texture, std::get<TextureDescriptor>(info->description), d.baseMip, d.levels};
}

ComputeLayout describe(const HandleAllocator&, const ProgramDescriptor& d) {
    return {d.bindings, d.localSize, d.pushConstantBytes};
}

ComputeLayout describe(const HandleAllocator& handles, const PipelineState& d) {
    return std::get<ComputeLayout>(handles.acquire(d.program.id())->description);
}
} // namespace

#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type)                                                 \
    handle DriverApi::name(type args, std::string label) {                                                   \
        requireSpace();                                                                                      \
        validate(args);                                                                                      \
        auto id = handles_->reserve<Kind::handle>(std::move(label));                                         \
        try {                                                                                                \
            handles_->describe({id.id(), describe(*handles_, args)});                                        \
            stream_.name(id, std::move(args));                                                               \
        } catch (...) {                                                                                      \
            handles_->discard(id.id());                                                                      \
            throw;                                                                                           \
        }                                                                                                    \
        return id;                                                                                           \
    }
#define RENDER_HARDWARE_INTERFACE_OP(name, type)                                                             \
    void DriverApi::name(type args) {                                                                        \
        requireSpace();                                                                                      \
        validate(args);                                                                                      \
        stream_.name(std::move(args));                                                                       \
    }
#include "DriverAPI.inc"
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

void DriverApi::validate(const ResourceId& id) {
    handles_->close(id);
}

void DriverApi::validate(const ViewDescriptor& v) {
    handles_->check(v.texture.id());
}

void DriverApi::validate(const PipelineState& p) {
    handles_->check(p.program.id());
}

void DriverApi::validate(const Barrier& b) {
    handles_->check(b.resource);
}

void DriverApi::validate(const Upload& u) {
    handles_->check(u.target.id());
}

void DriverApi::validate(const Readback& r) {
    handles_->check(r.source.id());
}

void DriverApi::validate(const CopyTexture& c) {
    handles_->check(c.source.id());
    handles_->check(c.target.id());
}

void DriverApi::validate(const CopyBuffer& c) {
    handles_->check(c.source.id());
    handles_->check(c.target.id());
}

void DriverApi::validate(const PixelBufferDescriptor& p) {
    handles_->check(p.buffer.id());
    handles_->check(p.texture.id());
}

void DriverApi::validate(const Dispatch& d) {
    handles_->check(d.pipeline.id());
    for (const auto& binding : d.descriptors) {
        if (auto* range = std::get_if<BufferRange>(&binding.resource)) {
            handles_->check(range->buffer.id());
        } else {
            auto image = std::get<ImageBinding>(binding.resource);
            handles_->check(image.view.id());
            if (image.sampler) {
                handles_->check(image.sampler.id());
            }
        }
    }
}

Completion DriverApi::submit(CallbackHandler callback) {
    if (!handles_) {
        throw std::logic_error("Driver not ready");
    }
    auto result = queue_->publish(stream_, std::move(callback));
    result.owner = handles_->owner();
    result.recording = recording_++;
    cancelled_.reset();
    return result;
}

void DriverApi::cancel() {
    // Undo closes before dropping reservations, including create+destroy pairs.
    for (auto& command : stream_.commands()) {
        if (auto* op = std::get_if<Cmd_destroy>(&command)) {
            handles_->reopen(op->args);
        }
    }
    for (auto& command : stream_.commands()) {
        std::visit(
            [&](auto& op) {
                if constexpr (requires { op.id; }) {
                    handles_->discard(op.id.id());
                }
            },
            command
        );
    }
    stream_.clear();
    if (cancelled_) {
        *cancelled_ = true;
    }
    cancelled_.reset();
    ++recording_;
}

void DriverApi::close() {
    if (closed_) {
        return;
    }
    closed_ = true;
    queue_->close();
    cancel();
}

} // namespace heisenberg::RenderHardwareInterface
