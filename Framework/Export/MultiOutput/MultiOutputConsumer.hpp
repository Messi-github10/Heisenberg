#pragma once

#include <map>

#include <Export/Consumer/IExportConsumer.hpp>
#include <Export/Session/VideoPassState.hpp>
#include <Export/Consumer/AvformatConsumer.hpp>
#include <Export/Progress/ExportProgressTracker.hpp>

namespace heisenberg {
class MultiOutputConsumer final : public IExportConsumer {
  public:
    MultiOutputConsumer(
        ResolvedExportConfiguration&,
        const TimelineSettings&,
        ExportProgressTracker&,
        ExportResult&,
        const VideoPassState* passes
    );
    void open(size_t index, void* stagingHandle) override;
    void run(IExportSource&, const std::function<void()>& checkpoint, std::stop_token) override;
    void drain(const std::function<void()>& check) override;
    void finish(const std::function<void()>& check) override;

  private:
    const ResolvedExportConfiguration& config_;
    const TimelineSettings& project_;
    ExportProgressTracker& tracker_;
    ExportResult& result_;
    std::map<Conversion, std::shared_ptr<AVFrame>> minimumInputs_;
    std::vector<std::unique_ptr<AvformatConsumer>> outputs_;
};
} // namespace heisenberg
