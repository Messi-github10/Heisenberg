#pragma once
#include "IExportSource.hpp"
#include <Export/ExportTypes.hpp>
#include <stop_token>

namespace heisenberg {
class ExportProgressTracker;
class TimelineSettings;
class VideoPassState;

// Owner-thread operations. Construction negotiates codecs, open writes a
// header, finish checks close. Destruction without finish aborts the output.
class IExportConsumer {
public:
    virtual ~IExportConsumer() = default;
    virtual void open(size_t index, void* stagingHandle) = 0;
    virtual void run(IExportSource&, const std::function<void()>& checkpoint, std::stop_token) = 0;
    virtual void drain(const std::function<void()>& check) = 0;
    virtual void finish(const std::function<void()>& check) = 0;
};

std::unique_ptr<IExportConsumer> prepareFileConsumer(ResolvedExportConfiguration&, const TimelineSettings&,
                                                     ExportProgressTracker&, ExportResult&, const VideoPassState*);
} // namespace heisenberg
