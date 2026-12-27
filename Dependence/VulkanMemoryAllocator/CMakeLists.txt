# Vulkan Memory Allocator 3.4.0 (MIT). Define VMA_IMPLEMENTATION in one consumer source file.
add_library(VulkanMemoryAllocator INTERFACE)
target_include_directories(VulkanMemoryAllocator INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(VulkanMemoryAllocator INTERFACE vulkan_headers)
