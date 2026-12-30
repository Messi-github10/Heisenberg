add_library(HeisenbergRhiHandles STATIC
    Handle/HandleAllocator.cpp
    Handle/HandleDebug.cpp
)
target_include_directories(HeisenbergRhiHandles PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../.."
)

if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergRenderHardwareInterface STATIC
    CommandBufferQueue/CircularBuffer.cpp
    CommandBufferQueue/CommandBufferQueue.cpp
    CommandStream/CommandStream.cpp
    Driver/Driver.cpp
    Driver/DriverFactory.cpp
    Driver/Lifetime/DriverResourceRegistry.cpp
    Driver/Lifetime/InFlightResources.cpp
    DriverApi/DriverApi.cpp
    DriverApi/ResourceUpload.cpp
)
target_link_libraries(HeisenbergRenderHardwareInterface PUBLIC
    HeisenbergThreadSystem
    HeisenbergRhiHandles
    HeisenbergGpuLifetime
)

add_subdirectory(Driver/VulkanDriver)
