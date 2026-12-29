#pragma once

#include <string>

namespace heisenberg::renderer {

struct VideoOutput {
    bool enabled = false;
    bool hdrProject = false;
    bool bt2390 = false;
    float peakNits = 1000;
    // Reference comparisons can explicitly disable final SDR dithering.
    bool dither = true;
};

enum class ColorOutputIntent { Colorimetric, CodePreserving };

struct ColorOutputRequest {
    std::string display;
    std::string view;
    std::string colorSpace;
    ColorOutputIntent intent = ColorOutputIntent::Colorimetric;
    VideoOutput video;
};

namespace color {
bool preservesPreviewCodes(const ColorOutputRequest& resolved);
}
} // namespace heisenberg::renderer
