#include "VideoPassState.hpp"

#include <Models/Timeline.hpp>

#include <stdexcept>

namespace heisenberg {
namespace fs = std::filesystem;

VideoPassState::VideoPassState(const ResolvedExportConfiguration& c, std::vector<std::string>& warnings)
    : warnings_(warnings) {
    root_ = fs::temp_directory_path() / ("heisenberg-passes-" + makeUuid());
    for (size_t i = 0; i < c.targets.size(); ++i) {
        paths_.push_back(root_ / (std::to_string(i) + ".stats"));
    }
    if (!fs::create_directory(root_)) {
        throw std::runtime_error("Cannot reserve video analysis directory");
    }
}

std::string VideoPassState::path(size_t i) const {
    const auto text = paths_.at(i).u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

void VideoPassState::seal() {
    for (const auto& base : paths_) {
        if (!fs::is_regular_file(base) || !fs::file_size(base)) {
            throw std::runtime_error("Video analysis did not produce statistics");
        }
        for (const auto* suffix : {"", ".mbtree"}) {
            auto p = base;
            p += suffix;
            if (fs::exists(p)) {
                sealed_[p] = {fs::file_size(p), fs::last_write_time(p)};
            }
        }
    }
}

void VideoPassState::verify() const {
    for (const auto& [file, record] : sealed_) {
        if (fs::is_symlink(file) || fs::file_size(file) != record.size ||
            fs::last_write_time(file) != record.modified) {
            throw std::runtime_error("Video analysis statistics were replaced");
        }
    }
}

VideoPassState::~VideoPassState() {
    try {
        std::error_code ec;
        for (const auto& base : paths_) {
            for (const auto* suffix : {"", ".temp", ".mbtree", ".mbtree.temp"}) {
                auto p = base;
                p += suffix;
                fs::remove(p, ec);
            }
        }
        fs::remove(root_, ec);
        if (ec) {
            warnings_.push_back("Cannot remove video analysis directory " + root_.string());
        }
    } catch (...) {
    }
}
} // namespace heisenberg
