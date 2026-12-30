add_library(HeisenbergVulkanDriver STATIC
    VulkanBuffer.cpp
    VulkanCommands.cpp
    VulkanDescriptors.cpp
    VulkanDriver.cpp
    VulkanImageResource.cpp
    VulkanInterop.cpp
    VulkanPipelineCache.cpp
    VulkanProgram.cpp
    VulkanSamplerCache.cpp
    VulkanSync.cpp
    VulkanTexture.cpp
)
target_link_libraries(HeisenbergVulkanDriver
    PUBLIC HeisenbergRenderHardwareInterface
    PRIVATE
        HeisenbergGpuLifetime
        volk
        HeisenbergResourceSystem
        HeisenbergGpuRuntime
        HeisenbergUtiles
)
target_compile_definitions(HeisenbergVulkanDriver PRIVATE
    VK_USE_PLATFORM_WIN32_KHR
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
if(MSVC)
    target_compile_options(HeisenbergVulkanDriver PRIVATE /utf-8 /bigobj)
endif()

add_subdirectory(OperatorPrograms)
