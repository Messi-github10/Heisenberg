add_library(HeisenbergGpuRuntime STATIC
    LibPlacebo/PlaceboGpuContext.cpp
    LibPlacebo/PlaceboLog.cpp
    LibPlacebo/PlaceboSession.cpp
    LibPlacebo/PlaceboShaderCache.cpp
    GpuRuntime.cpp
    DXGI/DXGIAdapterEnumerator.cpp
    D3D11/D3D11Context.cpp
    Vulkan/VulkanContext.cpp
    Vulkan/AmfVulkanDevice.cpp
    Vulkan/MemoryAllocator/AllocationStats.cpp
    Vulkan/MemoryAllocator/MemoryAllocator.cpp
    Vulkan/MemoryAllocator/VmaImplementation.cpp
)
target_include_directories(HeisenbergGpuRuntime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_link_libraries(HeisenbergGpuRuntime PUBLIC HeisenbergResourceSystem
    PRIVATE HeisenbergUtiles libplacebo volk VulkanMemoryAllocator d3d11 dxgi)
target_compile_definitions(HeisenbergGpuRuntime PRIVATE VK_USE_PLATFORM_WIN32_KHR
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergGpuRuntime PRIVATE /utf-8 /bigobj)
endif()
