#pragma once
#include <RenderEngine/ColorManagement/Core/ColorConfiguration.hpp>

#include <OpenColorIO/OpenColorIO.h>

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace OCIO = OCIO_NAMESPACE;

namespace heisenberg::renderer::color {
struct ColorProcessor::Impl {
    OCIO::ConstProcessorRcPtr processor;
    OCIO::ConstCPUProcessorRcPtr cpu;
    mutable std::mutex gpuMutex;
    mutable std::shared_ptr<const GpuProgram> gpuSnapshot;
};

} // namespace heisenberg::renderer::color
