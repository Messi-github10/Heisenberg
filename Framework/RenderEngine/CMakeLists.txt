add_subdirectory(RenderHardwareInterface)
add_subdirectory(RenderCommandSystem)
if(NOT HEISENBERG_IMAGE_OPERATORS_ONLY)
    add_subdirectory(ParallelRendering)
endif()
add_subdirectory(RenderGraph)
add_subdirectory(ImageOperatorSystem)

if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()
add_subdirectory(MultithreadedRendering)

target_sources(HeisenbergRenderFrontend PRIVATE
    Backend/OpenColorIO/OcioConfig.cpp
    Backend/OpenColorIO/OcioGpuProgram.cpp
    ColorManagement/Core/ColorPipeline.cpp
    ColorManagement/Core/TransformPlan.cpp
    ColorManagement/DynamicMetadata/MetadataResolver.cpp
    ColorManagement/Input/InputResolver.cpp
    ColorManagement/Input/InputTransform.cpp
    ColorManagement/Mapping/GamutMapping.cpp
    ColorManagement/Mapping/ToneMapping.cpp
    ColorManagement/Output/OutputTransform.cpp
    FrameGraph.cpp
)

target_sources(HeisenbergRenderEngine PRIVATE
    Backend/LibPlacebo/PlaceboConverter.cpp
    Backend/LibPlacebo/PlaceboImage.cpp
    Backend/OpenColorIO/OcioGpuPass.cpp
    Backend/OpenColorIO/OcioGpuPipeline.cpp
    Blend/BlendPass.cpp
    Interop/TextureTransferRegistry.cpp
    Interop/VulkanToAmfFactory.cpp
    Interop/VulkanToCpuFactory.cpp
    Interop/VulkanToCudaFactory.cpp
    RenderEngine.cpp
    RenderedFrame.cpp
    TextureInput.cpp
    VideoNormalizer.cpp
)

add_library(HeisenbergRenderBackend STATIC
    Backend/LibPlacebo/PlaceboRenderConfig.cpp
    Backend/LibPlacebo/PlaceboRenderer.cpp
    Backend/LibPlacebo/PlaceboHDR.cpp
    Interop/FFmpegHardwareBridge.cpp
    Backend/LibPlacebo/PlaneUploader.cpp
    Interop/CpuToVulkanFactory.cpp
    Interop/D3D11ToVulkanFactory.cpp
)
target_include_directories(HeisenbergRenderBackend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergRenderBackend PRIVATE
    HeisenbergResourceSystem HeisenbergGpuRuntime HeisenbergUtiles
    libplacebo ffmpeg volk d3d11 dxgi)
target_compile_definitions(HeisenbergRenderBackend PRIVATE
    VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergRenderBackend PRIVATE /utf-8)
endif()
