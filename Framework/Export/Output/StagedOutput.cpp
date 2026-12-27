#include "StagedOutput.hpp"

#include <Models/Timeline.hpp>
#include <Composition/Grade/LutLibrary.hpp>

#include <windows.h>

#include <mutex>
#include <stdexcept>
#include <algorithm>
#include <cstring>
#include <cstddef>

namespace heisenberg {
namespace fs = std::filesystem;

namespace {
struct Identity {
    DWORD volume, high, low;
    uint64_t modified, size;
    bool operator==(const Identity&) const = default;
};

std::optional<Identity> identity(const fs::path& path) {
    HANDLE h = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            return {};
        }
        throw std::runtime_error("Cannot verify output file identity: " + std::to_string(GetLastError()));
    }
    BY_HANDLE_FILE_INFORMATION f{};
    const auto ok = GetFileInformationByHandle(h, &f);
    CloseHandle(h);
    if (!ok) {
        throw std::runtime_error("Cannot verify output file identity");
    }
    return Identity{
        f.dwVolumeSerialNumber, f.nFileIndexHigh, f.nFileIndexLow,
        (uint64_t(f.ftLastWriteTime.dwHighDateTime) << 32) | f.ftLastWriteTime.dwLowDateTime,
        (uint64_t(f.nFileSizeHigh) << 32) | f.nFileSizeLow
    };
}

bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec) && !ec) {
        return true;
    }
    const auto left = fs::weakly_canonical(fs::absolute(a));
    const auto right = fs::weakly_canonical(fs::absolute(b));
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

fs::path validate(const ExportSessionConfig& config, const ExportTarget& target) {
    if (target.outputPath.empty() || target.outputPath.find('\0') != std::string::npos) {
        throw std::runtime_error("Invalid output path");
    }
    const auto file = fs::absolute(fs::u8path(target.outputPath)).lexically_normal();
    const auto name = file.filename().wstring();
    if (name.empty() || name.find(L':') != std::wstring::npos || name.back() == L' ' || name.back() == L'.') {
        throw std::runtime_error("Invalid output filename");
    }
    if (!fs::is_directory(file.parent_path())) {
        throw std::runtime_error("Output directory does not exist");
    }
    const auto output = fs::canonical(file.parent_path()) / file.filename();
    for (const auto& track : config.plan.tracks) {
        for (const auto& clip : track.clips) {
            if (!clip.sourcePath.empty() && sameFile(output, fs::u8path(clip.sourcePath))) {
                throw std::runtime_error("Export output cannot replace an input media file");
            }
        }
    }
    for (const auto& [id, lut] : config.plan.gradeLuts) {
        if (lut && !lut->resourcePath.empty() && sameFile(output, lut->resourcePath)) {
            throw std::runtime_error("Export output cannot replace a grade LUT");
        }
    }
    for (const auto& path : config.protectedPaths) {
        if (!path.empty() && sameFile(output, fs::u8path(path))) {
            throw std::runtime_error("Export output cannot replace project documents or input media");
        }
    }
    if (fs::is_symlink(output) ||
        (fs::exists(output) && (!target.overwrite || !fs::is_regular_file(output)))) {
        throw std::runtime_error("Output already exists or is not a regular file");
    }
    return output;
}

std::mutex reservationMutex;
std::vector<fs::path> occupied;
} // namespace

struct OutputReservation::Impl {
    const ExportSessionConfig& config;
    std::vector<fs::path> paths;
    std::vector<std::optional<Identity>> originals;

    void checkAvailable() const {
        for (const auto& path : paths) {
            for (const auto& other : occupied) {
                if (sameFile(path, other)) {
                    throw std::runtime_error("Export output is in use");
                }
            }
        }
    }

    explicit Impl(const ExportSessionConfig& c) : config(c) {
        for (const auto& t : c.output.targets) {
            auto path = validate(c, t);
            for (const auto& previous : paths) {
                if (sameFile(path, previous)) {
                    throw std::runtime_error("Duplicate export output");
                }
            }
            originals.push_back(identity(path));
            paths.push_back(std::move(path));
        }
    }
};

void checkOutputPaths(const ExportSessionConfig& c) {
    // Inspect the same identities as preparation without taking a write lease.
    const OutputReservation::Impl candidate(c);
    std::lock_guard lock(reservationMutex);
    candidate.checkAvailable();
}

OutputReservation::OutputReservation(const ExportSessionConfig& c) : impl_(std::make_unique<Impl>(c)) {
    std::lock_guard lock(reservationMutex);
    impl_->checkAvailable();
    auto next = occupied;
    next.insert(next.end(), impl_->paths.begin(), impl_->paths.end());
    occupied.swap(next);
}

OutputReservation::~OutputReservation() {
    std::lock_guard lock(reservationMutex);
    for (const auto& p : impl_->paths) {
        std::erase(occupied, p);
    }
}

const fs::path& OutputReservation::path(size_t index) const {
    return impl_->paths.at(index);
}

bool OutputReservation::verify(size_t index) const {
    const auto& c = impl_->config;
    if (validate(c, c.output.targets.at(index)) != path(index) ||
        identity(path(index)) != impl_->originals.at(index)) {
        throw std::runtime_error("Output changed during export");
    }
    return c.output.targets[index].overwrite && impl_->originals[index].has_value();
}

StagedOutput::StagedOutput(const OutputReservation& r, size_t i, std::vector<std::string>& warnings)
    : reservation_(r), index_(i), warnings_(warnings) {
    for (int n = 0; n < 16; ++n) {
        staging_ = r.path(i).parent_path() / (L".heisenberg-" + fs::path(makeUuid()).wstring() + L".partial");
        // Retain the identity through AVIO open/close. Deny deletion and rename.
        auto h = CreateFileW(
            staging_.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr
        );
        if (h != INVALID_HANDLE_VALUE) {
            handle_ = h;
            return;
        }
        const auto e = GetLastError();
        if (e != ERROR_FILE_EXISTS && e != ERROR_ALREADY_EXISTS) {
            throw std::runtime_error("Cannot create staging file: " + std::to_string(e));
        }
    }
    throw std::runtime_error("Cannot allocate unique staging file");
}

std::string StagedOutput::path() const {
    const auto value = staging_.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

StagedOutput::~StagedOutput() {
    if (committed_) {
        if (handle_) {
            CloseHandle(handle_);
        }
        return;
    }
    if (handle_) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        if (!SetFileInformationByHandle(
                static_cast<HANDLE>(handle_), FileDispositionInfo, &disposition, sizeof(disposition)
            )) {
            try {
                warnings_.push_back(
                    "Cannot remove owned staging file " + path() + ": " + std::to_string(GetLastError())
                );
            } catch (...) {
            }
        }
        if (!CloseHandle(static_cast<HANDLE>(handle_))) {
            try {
                warnings_.push_back("Cannot close staging handle: " + std::to_string(GetLastError()));
            } catch (...) {
            }
        }
        handle_ = nullptr;
    }
}

void StagedOutput::commit() {
    if (!handle_ || committed_) {
        throw std::runtime_error("Staging output is not owned");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(static_cast<HANDLE>(handle_), &info)) {
        throw std::runtime_error("Cannot verify staging handle identity");
    }
    const auto stageId = identity(staging_);
    if (!stageId || stageId->volume != info.dwVolumeSerialNumber || stageId->high != info.nFileIndexHigh ||
        stageId->low != info.nFileIndexLow) {
        throw std::runtime_error("Staging file ownership changed");
    }
    const bool replace = reservation_.verify(index_);
    const auto& target = reservation_.path(index_);
    const std::wstring targetName(target.native());
    // FileRenameInfo scans FileName as a null-terminated string; keep a
    // terminator inside the buffer even though FileNameLength is exact.
    const size_t bytes = offsetof(FILE_RENAME_INFO, FileName) + (targetName.size() + 1) * sizeof(wchar_t);
    std::vector<unsigned char> storage(bytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
    rename->ReplaceIfExists = replace ? TRUE : FALSE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(targetName.size() * sizeof(wchar_t));
    std::memcpy(rename->FileName, targetName.data(), targetName.size() * sizeof(wchar_t));
    if (!SetFileInformationByHandle(
            static_cast<HANDLE>(handle_), FileRenameInfo, rename, static_cast<DWORD>(bytes)
        )) {
        throw std::runtime_error("Cannot commit export output: " + std::to_string(GetLastError()));
    }
    committed_ = true;
    if (!CloseHandle(static_cast<HANDLE>(handle_))) {
        handle_ = nullptr;
        throw std::runtime_error("Failed to close committed staging handle");
    }
    handle_ = nullptr;
}
} // namespace heisenberg
