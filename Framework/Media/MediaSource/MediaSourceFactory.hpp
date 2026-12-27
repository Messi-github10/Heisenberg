#pragma once

#include "IMediaSource.hpp"

namespace heisenberg::media_source {
std::unique_ptr<IMediaSource> createMediaSource();
}
