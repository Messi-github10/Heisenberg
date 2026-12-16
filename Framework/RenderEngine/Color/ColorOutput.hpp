#pragma once

#include <string>

namespace heisenberg::renderer {

enum class ColorOutputIntent {
    Colorimetric,
    CodePreserving
};

struct ColorOutputRequest {
    std::string display;
    std::string view;
    std::string colorSpace;
    ColorOutputIntent intent = ColorOutputIntent::Colorimetric;
};

} // namespace heisenberg::renderer
