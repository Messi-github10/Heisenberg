if(NOT HEISENBERG_IMAGE_OPERATORS_ONLY)
    include("${CMAKE_SOURCE_DIR}/CMake/TrackLayout.cmake")

    # Declare the owners before their subdirectories register sources.
    add_library(HeisenbergFramework STATIC)
    add_library(HeisenbergRenderFrontend OBJECT)
    add_library(HeisenbergRenderEngine OBJECT)

    add_subdirectory(Execution)
    add_subdirectory(Common)
    add_subdirectory(Models)
endif()

add_subdirectory(Resources)
add_subdirectory(RenderEngine)
add_subdirectory(Composition)
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_subdirectory(Editor)
add_subdirectory(Export)
add_subdirectory(Media)
add_subdirectory(Preview)
add_subdirectory(Project)
add_subdirectory(Output)

# Keep the frontend independent of native API headers and platform macros.
target_link_libraries(HeisenbergRenderFrontend PRIVATE
    HeisenbergThreadSystem
    HeisenbergRenderGraph
    HeisenbergEffectGraph
    HeisenbergUtiles
    ffmpeg
    nlohmann_json
    OpenColorIO::OpenColorIO
)

target_include_directories(HeisenbergRenderEngine PRIVATE
    "${CMAKE_SOURCE_DIR}/Dependence/GpuInterop/include"
)
target_link_libraries(HeisenbergRenderEngine PRIVATE
    HeisenbergRenderBackend
    HeisenbergGpuRuntime
    HeisenbergUtiles
    HeisenbergVulkanDriver
    HeisenbergMultithreadedRendering
    HeisenbergRenderCommandSystem
    HeisenbergImageOperatorSystem
    HeisenbergEffectGraph
    HeisenbergGpuResources
    HeisenbergImageOperatorPrograms
    Performance
    ffmpeg
    libplacebo
    volk
    d3d11
    dxgi
    nlohmann_json
    OpenColorIO::OpenColorIO
)
target_compile_definitions(HeisenbergRenderEngine PRIVATE
    VK_NO_PROTOTYPES
    VK_USE_PLATFORM_WIN32_KHR
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

target_include_directories(HeisenbergFramework
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_SOURCE_DIR}/Dependence/MediaInfo/include"
)
target_link_libraries(HeisenbergFramework
    PUBLIC
        HeisenbergResourceSystem
        HeisenbergMultithreadedRendering
        HeisenbergRenderCommandSystem
        HeisenbergImageOperatorSystem
        HeisenbergEffectGraph
        HeisenbergRenderHardwareInterface
        HeisenbergGpuResources
        HeisenbergThreadSystem
        ffmpeg
        nlohmann_json
    PRIVATE
        HeisenbergUtiles
        miniaudio
        OpenColorIO::OpenColorIO
        gdiplus
        HeisenbergRenderEngine
        HeisenbergOutputSystem
        HeisenbergGpuRuntime
        Performance
        HeisenbergRenderFrontend
        HeisenbergRenderBackend
        HeisenbergVulkanDriver
        HeisenbergImageOperatorPrograms
)
target_compile_definitions(HeisenbergFramework PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(HeisenbergRenderFrontend PRIVATE /utf-8 /bigobj)
    target_compile_options(HeisenbergRenderEngine PRIVATE /utf-8 /bigobj)
    target_compile_options(HeisenbergFramework PRIVATE /utf-8)
endif()

if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    heisenberg_track_layout(HEISENBERG_CLIP_LAYOUT
        TARGETS
            HeisenbergVideoMetadata
            HeisenbergMultithreadedRendering
            HeisenbergClipAppearance
            HeisenbergTimelineSettings
            HeisenbergRenderBackend
            HeisenbergRenderFrontend
            HeisenbergRenderEngine
            HeisenbergOutputSystem
            HeisenbergFramework
        HEADERS
            Models/Clip.hpp
            Common/VideoFrame.hpp
            Common/VideoMetadata.hpp
            Common/VideoSpec.hpp
            Common/VideoDelivery.hpp
            Common/ImageContract.hpp
            Models/ColorSettings.hpp
            Export/Configuration/ExportConfiguration.hpp
            Export/ExportEngine.hpp
            Preview/IPreviewer.hpp
            Output/Video/IVideoOutput.hpp
            Media/Encoder/VideoEncoder.hpp
            RenderEngine/ColorManagement/Output/OutputTarget.hpp
            RenderEngine/ColorManagement/Core/ColorConfiguration.hpp
            RenderEngine/ColorManagement/Core/ColorTypes.hpp
            RenderEngine/ColorManagement/Core/TransformPlan.hpp
            RenderEngine/ColorManagement/Input/InputResolver.hpp
            RenderEngine/ColorManagement/Input/InputTransform.hpp
            RenderEngine/RenderedFrame.hpp
            RenderEngine/RenderRequest.hpp
            Composition/CompositionPlan.hpp
            Composition/CompositionExecutor.hpp
            RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshot.hpp
            Common/AudioSelection.hpp
    )
endif()
