#include "ExportTimeline.hpp"

#include <stdexcept>
extern "C" {
#include <libavutil/mathematics.h>
}

namespace heisenberg {
namespace {
int64_t scale(int64_t n, int64_t mul, int64_t div, AVRounding round) {
    auto result = av_rescale_rnd(n, mul, div, round);
    if (result < 0 || result == INT64_MAX) {
        throw std::overflow_error("Export timestamp overflow");
    }
    return result;
}

void validate(Rational fps) {
    if (fps.numerator() <= 0 || fps.denominator() <= 0 || fps.numerator() > 1000000 ||
        fps.denominator() > 1000000) {
        throw std::invalid_argument("Invalid or unrepresentable frame rate");
    }
}

int64_t ticks(Rational fps, int rate) {
    if (rate <= 0 || rate > 384000) {
        throw std::invalid_argument("Invalid sample rate");
    }
    return int64_t(rate) * fps.denominator();
}
} // namespace

ExportTimeline::ExportTimeline(
    int64_t count,
    Rational project,
    ExportRange range,
    std::optional<Rational> output
)
    : project_(project), video_(output.value_or(project)), begin_(range.begin),
      end_(range.end.value_or(count)) {
    validate(project_);
    validate(video_);
    if (begin_ < 0 || begin_ >= end_ || end_ > count) {
        throw std::invalid_argument("Invalid export frame range");
    }
    const auto mul = int64_t(video_.numerator()) * project_.denominator();
    const auto div = int64_t(video_.denominator()) * project_.numerator();
    frames_ = scale(end_ - begin_, mul, div, AV_ROUND_UP);
    partial_ = frames_ != scale(end_ - begin_, mul, div, AV_ROUND_DOWN);
}

int64_t ExportTimeline::projectFrame(int64_t i) const {
    if (i < 0 || i >= frames_) {
        throw std::out_of_range("Output frame outside selection");
    }
    return begin_ + scale(
                        i, int64_t(project_.numerator()) * video_.denominator(),
                        int64_t(project_.denominator()) * video_.numerator(), AV_ROUND_DOWN
                    );
}

int64_t ExportTimeline::sampleStart(int rate) const {
    return scale(begin_, ticks(project_, rate), project_.numerator(), AV_ROUND_NEAR_INF);
}

int64_t ExportTimeline::samples(int rate) const {
    return scale(end_, ticks(project_, rate), project_.numerator(), AV_ROUND_NEAR_INF) - sampleStart(rate);
}

int64_t ExportTimeline::sampleBoundary(int64_t i, int rate) const {
    if (i < 0 || i > frames_) {
        throw std::out_of_range("Invalid audio boundary");
    }
    const auto total = samples(rate);
    if (i == frames_) {
        return total;
    }
    // Add only the remainders over a common denominator. Multiplying a
    // whole timeline position by both rate denominators could overflow.
    const int64_t p = project_.numerator(), v = video_.numerator();
    const auto a = (begin_ % p) * ticks(project_, rate) % p;
    const auto b = (i % v) * ticks(video_, rate) % v;
    const auto carry = (2 * (a * v + b * p) + p * v) / (2 * p * v);
    return scale(i, ticks(video_, rate), v, AV_ROUND_DOWN) + (carry - (2 * a >= p));
}
} // namespace heisenberg
