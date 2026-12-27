# Vulkan — pre-built Windows binaries from vcpkg (Apache 2.0 licensed)
# Dynamic dispatch (volk) owns the vk* symbols. Linking the loader import
# library into the same target can resolve writable function slots to code.
add_library(vulkan_headers INTERFACE)
add_library(vulkan INTERFACE)

target_include_directories(vulkan_headers INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}/windows/include"
)

target_link_libraries(vulkan INTERFACE vulkan_headers
    ${CMAKE_CURRENT_LIST_DIR}/windows/lib/vulkan-1.lib
)
