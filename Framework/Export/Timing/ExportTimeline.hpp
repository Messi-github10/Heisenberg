#pragma once

#include <Export/Configuration/ExportConfiguration.hpp>

namespace heisenberg {

// All positions are absolute project frames or zero-based output indices.
// Sample counts always subtract two rounded absolute boundaries.
class ExportTimeline {
  public:
    ExportTimeline(
        int64_t projectFrames,
        Rational projectRate,
        ExportRange range,
        std::optional<Rational> outputRate = {}
    );

    int64_t frames() const {
        return frames_;
    }

    int64_t begin() const {
        return begin_;
    }

    int64_t end() const {
        return end_;
    }

    Rational rate() const {
        return video_;
    }

    bool partialLastFrame() const {
        return partial_;
    }

    int64_t projectFrame(int64_t outputFrame) const;
    int64_t sampleStart(int rate) const;
    int64_t samples(int rate) const;
    int64_t sampleBoundary(int64_t outputFrame, int rate) const;

  private:
    Rational project_, video_;
    int64_t begin_, end_, frames_;
    bool partial_;
};
} // namespace heisenberg
