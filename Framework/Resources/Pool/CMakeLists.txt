add_library(HeisenbergGpuResourcePlanning STATIC TexturePool.cpp BufferPool.cpp)
target_include_directories(HeisenbergGpuResourcePlanning PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
if(MSVC)
    target_compile_options(HeisenbergGpuResourcePlanning PRIVATE /utf-8)
endif()
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergGpuLifetime STATIC
    ../Lifetime/DeferredDeletionQueue.cpp ../Lifetime/ExternalImageLease.cpp)
target_include_directories(HeisenbergGpuLifetime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_library(HeisenbergGpuResources STATIC
    ResourcePool.cpp ../Memory/RingBuffer.cpp ../Memory/RingBufferTracker.cpp
    ../Streaming/ResourceStreaming.cpp ../Streaming/ResidencyCache.cpp)
target_link_libraries(HeisenbergGpuResources PUBLIC
    HeisenbergGpuResourcePlanning HeisenbergGpuLifetime HeisenbergResourceBudget)
if(MSVC)
    target_compile_options(HeisenbergGpuLifetime PRIVATE /utf-8)
    target_compile_options(HeisenbergGpuResources PRIVATE /utf-8)
endif()
