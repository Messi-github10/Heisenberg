#pragma once

extern "C" {
#include <libplacebo/renderer.h>
}

namespace heisenberg::renderer {

// The pass controls sampling and target clearing. Color metadata belongs to the
// frames, including the distinction between OCIO output and video preview.
enum class PlaceboPass { Unpack, Normalize, Present, Export };

// Each caller gets a copy. Nested pointers refer only to libplacebo's immutable
// presets, so concurrent devices and render workers never share mutable params.
pl_render_params placeboRenderParams(PlaceboPass pass);

} // namespace heisenberg::renderer
