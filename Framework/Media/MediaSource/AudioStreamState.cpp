#include "AudioStreamState.hpp"

#include <Media/Demuxer/DemuxContext.hpp>

#include <cmath>
#include <filesystem>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace heisenberg::media_source {

uint64_t localVersion(const std::string& path) {
    if (path.empty() || path.find("://") != std::string::npos) {
        return 0;
    }
    std::error_code error;
    const auto file = std::filesystem::u8path(path);
    if (!std::filesystem::is_regular_file(file, error)) {
        return 0;
    }
    const auto modified = std::filesystem::last_write_time(file, error);
    if (error) {
        return 0;
    }
    const auto size = std::filesystem::file_size(file, error);
    if (error) {
        return 0;
    }
    return static_cast<uint64_t>(modified.time_since_epoch().count()) ^ (size * 0x9e3779b97f4a7c15ULL);
}

StreamList describeAudio(const std::vector<Stream>& streams) {
    StreamList list;
    for (const auto& s : streams) {
        if (!s.isAudio()) {
            continue;
        }
        const auto id = static_cast<AVCodecID>(s.codec.nativeCodecId);
        list.push_back(
            {s.index, s.codec.sampleRate(), s.codec.channels(), id, s.codec.audio.channelMask, s.isDefault,
             avcodec_find_decoder(id) != nullptr, s.language, s.title}
        );
    }
    return list;
}

std::optional<StreamList> probeAudio(const std::string& path) {
    demuxer::DemuxContext input;
    if (input.open(path) < 0 || !input.seekable()) {
        return {};
    }
    return describeAudio(input.streams());
}

MediaResult<StreamList> resolveAudio(const StreamList& all, const AudioSelection& selection, int outputs) {
    using Mode = AudioSelection::Mode;
    using Result = MediaResult<StreamList>;
    auto error = [](std::string message, Reason reason = Reason::MissingStream) {
        return Result{Status::Failure, {}, std::move(message), reason};
    };
    Result result;
    auto& chosen = result.value;
    switch (selection.mode) {
    case Mode::Disabled:
        return result;
    case Mode::First:
    case Mode::Automatic:
        for (const auto& s : all) {
            if (!s.decodable) {
                continue;
            }
            if (chosen.empty()) {
                chosen.push_back(s);
            }
            if (selection.mode == Mode::First) {
                break;
            }
            if (s.preferred) {
                chosen.front() = s;
                break;
            }
        }
        break;
    case Mode::All:
        chosen = all;
        break;
    case Mode::Absolute:
    case Mode::Ordinal:
        if (selection.indices.empty()) {
            return error("Empty audio selection");
        }
        for (int index : selection.indices) {
            const auto it = selection.mode == Mode::Ordinal
                                ? (index >= 0 && static_cast<size_t>(index) < all.size() ? all.begin() + index
                                                                                         : all.end())
                                : std::find_if(all.begin(), all.end(), [index](const auto& s) {
                                      return s.index == index;
                                  });
            if (it == all.end() || std::find(chosen.begin(), chosen.end(), *it) != chosen.end()) {
                return error("Invalid or duplicate audio stream " + std::to_string(index));
            }
            chosen.push_back(*it);
        }
        break;
    }
    int channels = 0;
    std::string missing;
    for (const auto& s : chosen) {
        if (!s.decodable) {
            missing += " " + std::to_string(s.index);
        }
        if (s.channels <= 0 || s.channels > 64 - channels || chosen.size() > 16) {
            return error("Unsupported channel budget at stream " + std::to_string(s.index), Reason::Resource);
        }
        channels += s.channels;
    }
    if (!missing.empty()) {
        return error("Unavailable audio streams" + missing);
    }
    for (const auto& route : selection.routes) {
        if (route.input < 0 || route.input >= channels || route.output < 0 || route.output >= outputs ||
            !std::isfinite(route.gain)) {
            return error("Audio route outside selected channel range");
        }
    }
    return result;
}

} // namespace heisenberg::media_source
