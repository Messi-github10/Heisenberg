#pragma once

#include <Export/ExportTypes.hpp>

#include <algorithm>
#include <chrono>

namespace heisenberg {
class ExportProgressTracker {
    using Clock = std::chrono::steady_clock;
    Clock::time_point baseline = Clock::now();
    double initial = 0;

  public:
    ExportProgress current;

    void resetRate() {
        baseline = Clock::now();
        initial = current.fraction;
        current.etaSeconds.reset();
    }

    void update() {
        double sum = 0;
        for (auto& target : current.targets) {
            target.fraction = target.video.total || !target.audio.empty() ? 1 : 0;
            auto account = [&](const ExportStreamProgress& s) {
                if (s.total) {
                    target.fraction = std::min(target.fraction, double(s.accepted) / s.total);
                }
            };
            account(target.video);
            for (const auto& a : target.audio) {
                account(a);
            }
            sum += target.fraction;
        }
        if (current.targets.empty()) {
            return;
        }
        const auto& primary = current.targets.front();
        current.completedFrames = primary.video.accepted;
        current.totalFrames = primary.video.total;
        if (!primary.audio.empty()) {
            current.completedSamples = primary.audio.front().accepted;
            current.totalSamples = primary.audio.front().total;
        }
        current.fraction =
            std::min(0.999, (current.pass - 1 + sum / current.targets.size()) / current.passes);
        const auto seconds = std::chrono::duration<double>(Clock::now() - baseline).count();
        const double delta = current.fraction - initial;
        if (seconds >= 0.25 && delta > 0 && current.fraction < 0.999) {
            current.etaSeconds = (1 - current.fraction) * seconds / delta;
        }
        if (seconds > 5 || current.fraction >= 0.999) {
            resetRate();
        }
    }
};
} // namespace heisenberg
