#pragma once

#include <Export/Consumer/IExportSource.hpp>
#include <Export/Session/ExportSessionConfig.hpp>
#include <Composition/CompositionExecutor.hpp>

namespace heisenberg {
class ExportPipeline final : public IExportSource {
  public:
    ExportPipeline(const ExportSessionConfig&, CompositionExecutor::Cancel);
    ~ExportPipeline();
    void collectWarnings(std::vector<std::string>& warnings) const;
    renderer::RenderedFrame videoFrame(int64_t) override;
    void download(const renderer::RenderedFrame&, AVFrame& yuv) override;
    std::shared_ptr<const AudioFrame>
    audioSamples(const std::string& bus, int64_t begin, int64_t end) override;

  private:
    struct Video;
    CompositionExecutor::Context context_;
    CompositionExecutor executor_;
    std::map<std::string, std::unique_ptr<CompositionExecutor>> buses_;
    std::unique_ptr<Video> video_;
};
} // namespace heisenberg
