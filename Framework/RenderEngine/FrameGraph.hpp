#pragma once

#include <Composition/EffectGraph/EffectGraph.hpp>

#include <array>

#include <Common/ImageFormat.hpp>
#include <RenderEngine/ImageOperatorSystem/OperatorRegistry/OperatorRegistry.hpp>
#include <RenderEngine/RenderGraph/GraphExecutor/GraphExecutor.hpp>

namespace heisenberg::renderer {

namespace rg = RenderGraph;
namespace rhi = RenderHardwareInterface;
namespace ops = ImageOperatorSystem;
using Image = rg::GraphResourceHandle;

// One session per renderer. Resources and compiled plans survive frame boundaries.
class RenderSession {
  public:
    struct Stats {
        uint64_t hits = 0, compilations = 0, lutUploads = 0, evictions = 0;
    };

    explicit RenderSession(size_t programCapacity = 32);
    Stats stats() const;
    ~RenderSession();
    RenderSession(const RenderSession&) = delete;
    RenderSession& operator=(const RenderSession&) = delete;
    size_t programCount() const;
    void prepareColorProgram(
        std::shared_ptr<const effects::GpuProgram> program,
        std::function<void(std::function<void()>)> postToRenderThread
    );
    std::string_view backend() const;
    const rhi::DriverCapabilities& capabilities() const;

  private:
    friend class FrameGraph;
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// Owned by the caller, one per active effect document. Snapshots hold no device handles.
struct EffectRuntime {
    ops::FrameTime time;
    std::optional<ops::ImageSpec> declaredInput;
    void setImage(media::ImageFormat, effects::GraphImageContract = effects::kWorkingImageContract);

    void setImage(
        media::VideoFormat video,
        effects::GraphImageContract semantics = effects::kWorkingImageContract
    ) {
        setImage(video.image(), semantics);
    }

    std::function<void(const ops::ImageSpec&)> onFormatChanged;
    std::function<void(effects::EffectNodeId, const ops::FrameTime&, effects::EffectParameter&)> prepare;

    void reset() {
        report_ = std::make_shared<Report>();
    }

    std::optional<ops::ImageSpec> port(effects::NodePin pin, bool output) const;
    std::shared_ptr<const rhi::Bytes> readback(effects::EffectNodeId) const;
    bool histogramBins(effects::EffectNodeId, std::array<uint32_t, 256>&) const;

  private:
    friend class FrameGraph;
    using Ports = std::map<std::pair<effects::EffectNodeId, int32_t>, ops::ImageSpec>;

    struct Report {
        Ports inputs, outputs;
        std::map<effects::EffectNodeId, std::shared_ptr<rhi::Bytes>> results;
        rhi::Completion ready;
    };

    std::shared_ptr<Report> report_ = std::make_shared<Report>();
};

class FrameGraph {
  public:
    explicit FrameGraph(RenderSession&);
    ~FrameGraph();
    FrameGraph(const FrameGraph&) = delete;
    FrameGraph& operator=(const FrameGraph&) = delete;
    Image input(rhi::ExternalImage, rg::ImageContract);
    Image color(
        Image,
        const effects::GpuProgram&,
        rg::ImageContract,
        rhi::Format output = rhi::Format::RGBA16F,
        rhi::Usage usage = rhi::Usage::Sampled | rhi::Usage::Storage
    );
    using Conversion =
        std::function<std::shared_ptr<const effects::GpuProgram>(const std::string&, const std::string&)>;
    Image
    effects(Image, const effects::EffectGraph&, const Conversion& convert = {}, EffectRuntime* = nullptr);
    void setExternalInput(effects::EffectNodeId, uint32_t index, Image);

    void setLutImage(effects::EffectNodeId id, Image image) {
        setExternalInput(id, 0, image);
    }

    // Borrowed image owners must retain storage until completion.
    rhi::Completion submitTo(Image, rhi::ExternalImage);
    // Return the original borrowed image through its lease, without a second allocation.
    rhi::Completion submitAlias(Image);

    ops::ExpansionContext expansion() {
        return {*graph_, request_.parameters, {}, {}};
    }

    ops::ImageSpec spec(Image) const;

    // An imported input may only be sampleable. A separate destination is writable.
    ops::ImageSpec outputSpec(Image image) const {
        auto output = spec(image);
        output.texture.usage = output.texture.usage | rhi::Usage::Storage;
        return output;
    }

    void renderTo(Image, rhi::ExternalImage, const std::function<bool()>& cancelled = {});

  private:
    rhi::Completion submit();
    ops::Images extension(const effects::EffectNodeDesc&, ops::Images, EffectRuntime*);
    Image identityLut();
    Image copy(Image);
    std::map<std::pair<effects::EffectNodeId, uint32_t>, Image> extras_;
    std::optional<Image> identity_;

    struct Pending {
        std::weak_ptr<EffectRuntime::Report> destination;
        EffectRuntime::Report report;
    };

    std::vector<Pending> pending_;
    RenderSession::Impl& session_;
    std::shared_ptr<rg::GraphBuilder> graph_;
    rg::GraphRequest request_;
    std::map<Image, rhi::ExternalImage> external_;
    std::map<rhi::Texture, Image> tables_;
    bool submitted_ = false;
};

} // namespace heisenberg::renderer
