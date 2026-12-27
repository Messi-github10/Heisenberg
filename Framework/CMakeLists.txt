# Keep the application source list independent of retired renderer directories.
file(GLOB_RECURSE FRAMEWORK_SOURCES CONFIGURE_DEPENDS
    Common/*.cpp Composition/*.cpp Editor/*.cpp Export/*.cpp Models/*.cpp
    MultiMedia/*.cpp Preview/*.cpp Project/*.cpp
    RenderEngine/Interop/TextureInput.cpp RenderEngine/Interop/CpuDownload.cpp RenderEngine/Interop/EncoderSurface.cpp
    RenderEngine/Interop/CudaSurface.cpp RenderEngine/Interop/AmfSurface.cpp
    RenderEngine/Blend/*.cpp RenderEngine/Color/*.cpp RenderEngine/Presentation/*.cpp)
file(GLOB render_frontend CONFIGURE_DEPENDS RenderEngine/*.cpp)
list(APPEND FRAMEWORK_SOURCES ${render_frontend})
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/Test/")
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/Composition/EffectGraph/")
add_subdirectory(ThreadSystem)
add_subdirectory(ResourceSystem)
add_subdirectory(ResourceSystem/Runtime)
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/(Models/(TimelineSettings|ClipAppearance|BlendMode|Interpolation))\\.cpp$")
add_library(HeisenbergClipAppearance STATIC Models/ClipAppearance.cpp Models/BlendMode.cpp Models/Interpolation.cpp)
target_include_directories(HeisenbergClipAppearance PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergClipAppearance PUBLIC nlohmann_json)
add_library(HeisenbergTimelineSettings STATIC Models/TimelineSettings.cpp)
target_include_directories(HeisenbergTimelineSettings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergTimelineSettings PUBLIC ffmpeg)
if(MSVC)
    target_compile_options(HeisenbergClipAppearance PRIVATE /utf-8)
    target_compile_options(HeisenbergTimelineSettings PUBLIC /utf-8)
endif()

add_subdirectory(RenderEngine/RenderHardwareInterface)
add_subdirectory(RenderEngine/RenderCommandSystem)
add_subdirectory(RenderEngine/ParallelRendering)
add_subdirectory(RenderEngine/RenderGraph)
add_subdirectory(RenderEngine/ImageOperatorSystem)
add_subdirectory(Composition/EffectGraph)
add_subdirectory(RenderEngine/MultithreadedRendering)

set(VULKAN_SDK_PATH "D:/Environment/VulkanSDK" CACHE PATH
    "Path to the Vulkan SDK used to compile image operator shaders")
find_program(GLSLANG_VALIDATOR
    NAMES glslangValidator
    HINTS "$ENV{VULKAN_SDK}/Bin" "${VULKAN_SDK_PATH}/Bin"
    REQUIRED
)
find_program(SPIRV_VAL
    NAMES spirv-val
    HINTS "$ENV{VULKAN_SDK}/Bin" "${VULKAN_SDK_PATH}/Bin"
    REQUIRED
)
add_subdirectory(RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms OperatorPrograms)

# These sources must compile without the native API include directories or
# platform macros used by the application and the external image adapters.
set(portable_sources ${FRAMEWORK_SOURCES})
set(portable_pattern "/(Composition/|Models/|RenderEngine/(FrameGraph|Color/ColorPipeline)[.]cpp$)")
list(FILTER portable_sources INCLUDE REGEX "${portable_pattern}")
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "${portable_pattern}")
add_library(HeisenbergRenderFrontend OBJECT ${portable_sources})
target_link_libraries(HeisenbergRenderFrontend PRIVATE
    HeisenbergThreadSystem
    HeisenbergRenderGraph HeisenbergEffectGraph HeisenbergUtiles
    ffmpeg nlohmann_json OpenColorIO::OpenColorIO
)
if(MSVC)
    target_compile_options(HeisenbergRenderFrontend PRIVATE /utf-8 /bigobj)
endif()

add_library(HeisenbergRenderBackend STATIC
    RenderEngine/Backend/LibPlacebo/PlaceboRenderer.cpp
    RenderEngine/Interop/FFmpegHardwareBridge.cpp
    RenderEngine/Interop/SoftwareFrameUploader.cpp
    RenderEngine/Interop/D3D11VulkanInterop.cpp
)
target_include_directories(HeisenbergRenderBackend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergRenderBackend PRIVATE
    HeisenbergResourceSystem HeisenbergGpuRuntime HeisenbergUtiles
    libplacebo ffmpeg volk d3d11 dxgi)
target_compile_definitions(HeisenbergRenderBackend PRIVATE
    VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergRenderBackend PRIVATE /utf-8)
endif()

# Native render sources receive SDK include directories only on this target.
set(native_render_sources ${FRAMEWORK_SOURCES})
list(FILTER native_render_sources INCLUDE REGEX "/RenderEngine/")
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/RenderEngine/")
set(nv12_shader "${CMAKE_CURRENT_SOURCE_DIR}/RenderEngine/Interop/Nv12.comp")
set(nv12_header "${CMAKE_CURRENT_BINARY_DIR}/Nv12Shader.hpp")
add_custom_command(OUTPUT "${nv12_header}"
    COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.2 "${nv12_shader}" -o Nv12.spv
    COMMAND "${SPIRV_VAL}" --target-env vulkan1.2 Nv12.spv
    COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.2 --vn nv12Shader "${nv12_shader}" -o "${nv12_header}"
    DEPENDS "${nv12_shader}" VERBATIM)
add_library(HeisenbergRenderEngine OBJECT "${nv12_header}" RenderEngine/Interop/PlaceboImage.cpp ${native_render_sources})
target_include_directories(HeisenbergRenderEngine PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/Dependence/GpuInterop/include")
target_link_libraries(HeisenbergRenderEngine PRIVATE
    HeisenbergRenderBackend HeisenbergGpuRuntime HeisenbergUtiles HeisenbergVulkanDriver
    HeisenbergMultithreadedRendering HeisenbergRenderCommandSystem HeisenbergImageOperatorSystem
    HeisenbergEffectGraph HeisenbergGpuResources HeisenbergImageOperatorPrograms
    Performance ffmpeg libplacebo volk d3d11 dxgi nlohmann_json OpenColorIO::OpenColorIO)
target_compile_definitions(HeisenbergRenderEngine PRIVATE
    VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergRenderEngine PRIVATE /utf-8 /bigobj)
endif()

add_library(HeisenbergFramework STATIC
    ${FRAMEWORK_SOURCES}
)

# A localized MSVC /showIncludes prefix can leave Ninja with zero dependencies
# for a translation unit. A stale sizeof(Clip) then breaks vector iteration in
# the editor. Keep all producers and consumers on the same layout even when
# the IDE and the build shell use different console encodings.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    set(clip_header "${CMAKE_CURRENT_SOURCE_DIR}/Models/Clip.hpp")
    set(selection_header "${CMAKE_CURRENT_SOURCE_DIR}/Common/AudioSelection.hpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${clip_header}" "${selection_header}")
    file(SHA256 "${clip_header}" clip_hash)
    file(SHA256 "${selection_header}" selection_hash)
    string(SHA256 clip_layout "${clip_hash}${selection_hash}")
    foreach(target HeisenbergClipAppearance HeisenbergRenderFrontend HeisenbergRenderEngine HeisenbergFramework)
        target_compile_definitions(${target} PUBLIC HEISENBERG_CLIP_LAYOUT="${clip_layout}")
    endforeach()
endif()

target_include_directories(HeisenbergFramework PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_SOURCE_DIR}/Dependence/MediaInfo/include
)

target_link_libraries(HeisenbergFramework PUBLIC
    HeisenbergResourceSystem
    HeisenbergMultithreadedRendering
    HeisenbergRenderCommandSystem
    HeisenbergImageOperatorSystem
    HeisenbergEffectGraph
    HeisenbergRenderHardwareInterface
    HeisenbergGpuResources
    HeisenbergThreadSystem
    ffmpeg
    HeisenbergUtiles
    miniaudio
    nlohmann_json
    OpenColorIO::OpenColorIO
    PRIVATE HeisenbergRenderEngine HeisenbergGpuRuntime
    Performance HeisenbergRenderFrontend HeisenbergRenderBackend HeisenbergVulkanDriver HeisenbergImageOperatorPrograms
)

target_compile_definitions(HeisenbergFramework PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(HeisenbergFramework PRIVATE /utf-8)
endif()
