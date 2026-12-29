#pragma once
#include <string>
#include <optional>

namespace heisenberg::output {
enum class MonitorMode { Auto, Sdr, Hdr };
enum class MonitorPath { Sdr, ScRgb, Pq };

struct DisplayState {
    void* monitor = nullptr;
    bool supported = false, active = false;
    float peak = 0, sdrWhite = 0;
    bool operator==(const DisplayState&) const = default;
};

DisplayState displayState(void* window);

struct SurfaceModes {
    bool extended = false, sdr = false, scRgb = false, pq = false;
    bool operator==(const SurfaceModes&) const = default;
};

// No driver calls here. A requested mode only becomes the reported path
// after validation, submission and swap have all succeeded.
class MonitorSelection {
  public:
    void begin(MonitorMode mode, bool managed, bool hdrProject, const DisplayState&, SurfaceModes);
    void reject();
    void suspend(const std::string& reason);
    void confirm();
    bool paused() const { return paused_; }
    bool retryNeeded() const { return paused_ || retriable_; }
    MonitorPath candidate() const { return candidate_; }
    const std::optional<MonitorPath>& actual() const { return actual_; }
    const std::string& status() const { return status_; }

  private:
    SurfaceModes available_;
    MonitorPath candidate_ = MonitorPath::Sdr;
    std::optional<MonitorPath> actual_;
    bool paused_ = false, retriable_ = false;
    std::string status_, reason_;
    void choose();
};
} // namespace heisenberg::output
