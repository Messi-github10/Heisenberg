#pragma once

#include <string>
struct AVFrame;

namespace heisenberg {
// Fill the planes of an empty software AVFrame. FFmpeg clones retain the
// allocation and any associated encoder slot until their last AVBufferRef.
bool allocatePooledFrame(AVFrame&, std::string task, bool encoder = false);
} // namespace heisenberg
