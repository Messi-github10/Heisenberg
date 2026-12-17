#include "FrameStatistics.hpp"

namespace heisenberg::MultithreadedRendering {

void FrameTotals::add(const FrameStatistics& s) {
    ++count;
    queued += s.queued;
    build += s.build;
    submission += s.submission;
    latency += s.latency;
    if (s.gpu) {
        ++gpuSamples;
        gpu += *s.gpu;
    }
}

void FrameStatisticsSummary::add(FrameSource source, const FrameStatistics& s) {
    auto& totals = source == FrameSource::Export ? exports :
                   source == FrameSource::Cache ? cache : preview;
    totals.add(s);
}

} // namespace heisenberg::MultithreadedRendering
