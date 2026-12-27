#pragma once

#include "ClipAppearance.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace heisenberg {

struct LayerGeometry {
    bool visible = true;
    double width = 1, height = 1;
    // Inverse affine mapping from normalized canvas coordinates to source UVs.
    std::array<float, 4> sourceX{1, 0, 0, 0}, sourceY{0, 1, 0, 0};
};

inline LayerGeometry layerGeometry(
    const Transform& t,
    double canvasW,
    double canvasH,
    double sourceW,
    double sourceH,
    double sar
) {
    if (!(canvasW > 0 && canvasH > 0 && sourceW > 0 && sourceH > 0 && sar > 0)) {
        throw std::invalid_argument("Invalid layer dimensions");
    }
    const double aspect = sourceW * sar / sourceH;
    const double fitW = std::min(canvasW, canvasH * aspect);
    const double fitH = std::min(canvasH, canvasW / aspect);
    const double width = fitW * t.width, height = fitH * t.height;
    const double radians = std::remainder(t.rotation, 360.0) * 3.14159265358979323846 / 180.0;
    const double c = std::cos(radians), s = std::sin(radians);
    const double centerX = canvasW * t.centerX, centerY = canvasH * t.centerY;
    const double boundX = (std::abs(c) * width + std::abs(s) * height) * 0.5;
    const double boundY = (std::abs(s) * width + std::abs(c) * height) * 0.5;
    if (centerX + boundX < 0 || centerX - boundX > canvasW || centerY + boundY < 0 ||
        centerY - boundY > canvasH) {
        return {false};
    }
    if (!(std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0)) {
        throw std::invalid_argument("Geometry size exceeds GPU coordinate range");
    }
    const double sx = (t.flipHorizontal ? -1.0 : 1.0) / width;
    const double sy = (t.flipVertical ? -1.0 : 1.0) / height;
    const auto coordinate = [](double v) {
        if (!(std::isfinite(v) && std::abs(v) <= 1.0e30)) {
            throw std::invalid_argument("Geometry transform exceeds GPU coordinate range");
        }
        return float(v);
    };
    const std::array<float, 4> rowX = {
        coordinate(c * canvasW * sx), coordinate(s * canvasH * sx),
        coordinate(0.5 - (c * centerX + s * centerY) * sx), 0
    };
    const std::array<float, 4> rowY = {
        coordinate(-s * canvasW * sy), coordinate(c * canvasH * sy),
        coordinate(0.5 - (-s * centerX + c * centerY) * sy), 0
    };
    return {true, width, height, rowX, rowY};
}

} // namespace heisenberg
