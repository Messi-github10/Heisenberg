#pragma once

#include <Export/Session/ExportSessionConfig.hpp>

#include <filesystem>
#include <memory>

namespace heisenberg {
void checkOutputPaths(const ExportSessionConfig&);

class OutputReservation {
  public:
    explicit OutputReservation(const ExportSessionConfig&);
    ~OutputReservation();
    OutputReservation(const OutputReservation&) = delete;
    const std::filesystem::path& path(size_t index) const;
    bool verify(size_t index) const;

  private:
    friend void checkOutputPaths(const ExportSessionConfig&);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class StagedOutput {
  public:
    StagedOutput(const OutputReservation&, size_t index, std::vector<std::string>& warnings);
    ~StagedOutput();
    StagedOutput(const StagedOutput&) = delete;
    std::string path() const;

    // Borrowed exclusive staging handle. Keep this object alive until muxer
    // finish/abort; consumers should use Muxer::open(handle()).
    void* handle() const noexcept {
        return handle_;
    }

    void commit();

  private:
    const OutputReservation& reservation_;
    size_t index_;
    std::vector<std::string>& warnings_;
    std::filesystem::path staging_;
    void* handle_ = nullptr;
    bool committed_ = false;
};
} // namespace heisenberg
