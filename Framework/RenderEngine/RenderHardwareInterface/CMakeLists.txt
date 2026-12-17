add_library(HeisenbergRhiHandles STATIC Handle/HandleAllocator.cpp Handle/HandleDebug.cpp)
target_include_directories(HeisenbergRhiHandles PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

file(GLOB_RECURSE render_hardware_interface_sources CONFIGURE_DEPENDS "*.cpp")
list(FILTER render_hardware_interface_sources EXCLUDE REGEX "/Driver/VulkanDriver/")
list(FILTER render_hardware_interface_sources EXCLUDE REGEX "/Driver/DriverFactory\\.cpp$")
list(FILTER render_hardware_interface_sources EXCLUDE REGEX "/Handle/")
file(GLOB backend_sources CONFIGURE_DEPENDS "Driver/VulkanDriver/*.cpp")
add_library(HeisenbergRenderHardwareInterface STATIC ${render_hardware_interface_sources})
add_library(HeisenbergVulkanDriver STATIC
    ${backend_sources}
    Driver/DriverFactory.cpp
    ../GpuResourceManagement/MemoryAllocator/AllocationStats.cpp
    ../GpuResourceManagement/MemoryAllocator/MemoryAllocator.cpp
    ../GpuResourceManagement/MemoryAllocator/VmaImplementation.cpp
    ../../Platform/Vulkan/VulkanContext.cpp
)
target_include_directories(HeisenbergRenderHardwareInterface PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_include_directories(HeisenbergVulkanDriver PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_link_libraries(HeisenbergRenderHardwareInterface PUBLIC HeisenbergThreadSystem HeisenbergRhiHandles)
target_link_libraries(HeisenbergVulkanDriver PUBLIC HeisenbergRenderHardwareInterface PRIVATE HeisenbergGpuLifetime volk VulkanMemoryAllocator HeisenbergUtiles)
target_compile_definitions(HeisenbergVulkanDriver PRIVATE
    VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergVulkanDriver PRIVATE /utf-8 /bigobj)
endif()
