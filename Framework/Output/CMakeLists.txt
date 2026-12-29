add_library(HeisenbergOutputSystem OBJECT
    OutputSystem.cpp
    Audio/AudioDevice.cpp
    Device/AudioDeviceEnumerator.cpp
    Device/DisplayEnumerator.cpp
    Video/VideoOutput.cpp
    Video/VideoPresenter.cpp
    Video/Monitor.cpp
    Video/SwapChain.cpp)
target_include_directories(HeisenbergOutputSystem PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergOutputSystem PRIVATE
    HeisenbergGpuRuntime HeisenbergRenderBackend HeisenbergVulkanDriver
    HeisenbergUtiles HeisenbergEffectGraph miniaudio ffmpeg libplacebo volk user32 dxgi)
target_compile_definitions(HeisenbergOutputSystem PRIVATE
    VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(HeisenbergOutputSystem PRIVATE /utf-8 /bigobj)
endif()
