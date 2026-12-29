# Keep the application source list independent of retired renderer directories.
file(GLOB_RECURSE FRAMEWORK_SOURCES CONFIGURE_DEPENDS
    Common/*.cpp Composition/*.cpp Editor/*.cpp Export/*.cpp Models/*.cpp
    Media/*.cpp Preview/*.cpp Project/*.cpp
    RenderEngine/Interop/VulkanToCpuFactory.cpp
    RenderEngine/Interop/TextureTransferRegistry.cpp
    RenderEngine/Interop/VulkanToCudaFactory.cpp RenderEngine/Interop/VulkanToAmfFactory.cpp
    RenderEngine/Blend/*.cpp RenderEngine/ColorManagement/*.cpp RenderEngine/Backend/OpenColorIO/*.cpp)
file(GLOB render_frontend CONFIGURE_DEPENDS RenderEngine/*.cpp)
list(APPEND FRAMEWORK_SOURCES ${render_frontend})
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/Test/")
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/Composition/EffectGraph/")
add_subdirectory(Execution)
add_subdirectory(Resources)
add_subdirectory(Resources/Runtime)
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/(Models/(TimelineSettings|ClipAppearance|BlendMode|Interpolation))\\.cpp$")
add_library(HeisenbergClipAppearance STATIC Models/ClipAppearance.cpp Models/BlendMode.cpp Models/Interpolation.cpp)
target_include_directories(HeisenbergClipAppearance PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergClipAppearance PUBLIC nlohmann_json)
# VideoFrame's inline constructors are used by render-only clients as well.
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "/Common/VideoMetadata[.]cpp$")
add_library(HeisenbergVideoMetadata STATIC Common/VideoMetadata.cpp)
target_include_directories(HeisenbergVideoMetadata PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergVideoMetadata PUBLIC ffmpeg)
add_library(HeisenbergTimelineSettings STATIC Models/TimelineSettings.cpp)
target_include_directories(HeisenbergTimelineSettings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HeisenbergTimelineSettings PUBLIC ffmpeg)
if(MSVC)
    target_compile_options(HeisenbergVideoMetadata PRIVATE /utf-8)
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
include("${CMAKE_SOURCE_DIR}/CMake/CompileGPUProgram.cmake")
add_subdirectory(RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms OperatorPrograms)

# These sources must compile without the native API include directories or
# platform macros used by the application and the external image adapters.
set(portable_sources ${FRAMEWORK_SOURCES})
set(portable_pattern "/(Composition/|Models/|RenderEngine/(FrameGraph|ColorManagement/(Core|Input|DynamicMetadata|Output|Mapping)/.*|Backend/OpenColorIO/(OcioConfig|OcioGpuProgram))[.]cpp$)")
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
    RenderEngine/Backend/LibPlacebo/PlaceboRenderConfig.cpp
    RenderEngine/Backend/LibPlacebo/PlaceboRenderer.cpp
    RenderEngine/Backend/LibPlacebo/PlaceboHDR.cpp
    RenderEngine/Interop/FFmpegHardwareBridge.cpp
    RenderEngine/Backend/LibPlacebo/PlaneUploader.cpp
    RenderEngine/Interop/CpuToVulkanFactory.cpp
    RenderEngine/Interop/D3D11ToVulkanFactory.cpp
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
set(native_render_pattern "/(RenderEngine/|Media/Encoder/Backend/EncoderSurface[.]cpp$)")
list(FILTER native_render_sources INCLUDE REGEX "${native_render_pattern}")
list(FILTER FRAMEWORK_SOURCES EXCLUDE REGEX "${native_render_pattern}")
add_library(HeisenbergRenderEngine OBJECT ${native_render_sources})
target_sources(HeisenbergRenderEngine PRIVATE
    RenderEngine/Backend/LibPlacebo/PlaceboConverter.cpp
    RenderEngine/Backend/LibPlacebo/PlaceboImage.cpp)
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

add_subdirectory(Output)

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
    set(frame_headers Common/VideoFrame.hpp Common/VideoMetadata.hpp Common/VideoSpec.hpp Common/VideoDelivery.hpp
        Common/ImageContract.hpp Models/ColorSettings.hpp Export/Configuration/ExportConfiguration.hpp Export/ExportEngine.hpp
        Preview/IPreviewer.hpp Output/Video/IVideoOutput.hpp Media/Encoder/VideoEncoder.hpp
        RenderEngine/ColorManagement/Output/OutputTarget.hpp
        RenderEngine/ColorManagement/Core/ColorConfiguration.hpp
        RenderEngine/ColorManagement/Core/ColorTypes.hpp
        RenderEngine/ColorManagement/Core/TransformPlan.hpp
        RenderEngine/ColorManagement/Input/InputResolver.hpp
        RenderEngine/ColorManagement/Input/InputTransform.hpp
        RenderEngine/RenderedFrame.hpp RenderEngine/RenderRequest.hpp
        Composition/CompositionPlan.hpp Composition/CompositionExecutor.hpp
        RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshot.hpp)
    foreach(header IN LISTS frame_headers)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${header}")
        file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${header}" frame_hash)
        string(APPEND clip_hash "${frame_hash}")
    endforeach()
    string(SHA256 clip_layout "${clip_hash}${selection_hash}")
    foreach(target HeisenbergVideoMetadata HeisenbergMultithreadedRendering HeisenbergClipAppearance HeisenbergTimelineSettings HeisenbergRenderBackend HeisenbergRenderFrontend HeisenbergRenderEngine HeisenbergOutputSystem HeisenbergFramework)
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
    PRIVATE gdiplus HeisenbergRenderEngine HeisenbergOutputSystem HeisenbergGpuRuntime
    Performance HeisenbergRenderFrontend HeisenbergRenderBackend HeisenbergVulkanDriver HeisenbergImageOperatorPrograms
)

target_compile_definitions(HeisenbergFramework PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(HeisenbergFramework PRIVATE /utf-8)
endif()
