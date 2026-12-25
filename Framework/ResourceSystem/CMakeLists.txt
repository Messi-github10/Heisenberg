# Localized MSVC /showIncludes output can leave Ninja with zero header
# dependencies. Keep both sides of the resource ABI on the same layout.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    file(GLOB_RECURSE resource_headers CONFIGURE_DEPENDS "*.hpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${resource_headers})
    set(resource_layout "")
    foreach(header IN LISTS resource_headers)
        file(SHA256 "${header}" header_hash)
        string(APPEND resource_layout "${header_hash}")
    endforeach()
    string(SHA256 resource_layout "${resource_layout}")
endif()

add_library(HeisenbergResourceBudget STATIC Budget/ResourceBudget.cpp)
target_link_libraries(HeisenbergResourceBudget PRIVATE Performance)
add_library(HeisenbergResourceVulkan STATIC
    Vulkan/VulkanContext.cpp
    Vulkan/MemoryAllocator/AllocationStats.cpp
    Vulkan/MemoryAllocator/MemoryAllocator.cpp
    Vulkan/MemoryAllocator/VmaImplementation.cpp)
target_link_libraries(HeisenbergResourceVulkan PRIVATE HeisenbergResourceBudget volk VulkanMemoryAllocator HeisenbergUtiles)
add_library(HeisenbergResourceSystem STATIC
    ResourceSystem.cpp Device/DeviceManager.cpp Device/DeviceSelector.cpp
    DXGI/DXGIAdapterEnumerator.cpp D3D11/D3D11Context.cpp
    Software/CpuBufferPool.cpp Monitor/ResourceMonitor.cpp)
target_link_libraries(HeisenbergResourceSystem PRIVATE Performance HeisenbergResourceBudget HeisenbergResourceVulkan
    HeisenbergUtiles d3d11 dxgi volk)
foreach(t HeisenbergResourceSystem HeisenbergResourceVulkan HeisenbergResourceBudget)
    target_include_directories(${t} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_compile_definitions(${t} PRIVATE VK_USE_PLATFORM_WIN32_KHR
        VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 NOMINMAX WIN32_LEAN_AND_MEAN)
    if(resource_layout)
        target_compile_definitions(${t} PUBLIC HEISENBERG_RESOURCE_LAYOUT="${resource_layout}")
    endif()
    if(MSVC)
        target_compile_options(${t} PRIVATE /utf-8 /bigobj)
    endif()
endforeach()
