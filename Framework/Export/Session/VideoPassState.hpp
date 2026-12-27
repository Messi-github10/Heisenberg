#pragma once

#include <Export/Configuration/ResolvedExportConfiguration.hpp>

#include <filesystem>

namespace heisenberg {
// A private, exclusively created directory prevents libx264's temporary
// suffixes and mbtree sidecars from colliding with other targets/sessions.
class VideoPassState {
  public:
    VideoPassState(const ResolvedExportConfiguration&, std::vector<std::string>& warnings);
    ~VideoPassState();
    VideoPassState(const VideoPassState&) = delete;
    std::string path(size_t index) const;
    void seal();
    void verify() const;

  private:
    struct Record {
        uintmax_t size;
        std::filesystem::file_time_type modified;
    };

    std::filesystem::path root_;
    std::vector<std::filesystem::path> paths_;
    std::map<std::filesystem::path, Record> sealed_;
    std::vector<std::string>& warnings_;
};
} // namespace heisenberg
