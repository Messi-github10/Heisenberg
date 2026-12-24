#pragma once
#include <Export/Consumer/IExportSource.hpp>
#include <Export/Session/ExportSessionConfig.hpp>
#include <Composition/CompositionExecutor.hpp>

namespace heisenberg {
class ExportPipeline final : public IExportSource {
public:
    ExportPipeline(const ExportSessionConfig&, CompositionExecutor::Cancel, size_t window);
    ~ExportPipeline();
    Readback videoFrame(int64_t) override;
    std::shared_ptr<const AudioFrame> audioSamples(const std::string& bus, int64_t begin, int64_t end) override;

private:
    struct Video;
    CompositionExecutor::Context context_;
    CompositionExecutor executor_;
    std::map<std::string, std::unique_ptr<CompositionExecutor>> buses_;
    std::unique_ptr<Video> video_;
};
} // namespace heisenberg
