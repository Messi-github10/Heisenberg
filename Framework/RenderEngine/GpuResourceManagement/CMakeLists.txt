add_library(HeisenbergGpuResourcePlanning STATIC
    ResourcePool/TexturePool.cpp
    ResourcePool/BufferPool.cpp
    TransientAllocator/TransientAllocator.cpp)
target_include_directories(HeisenbergGpuResourcePlanning PUBLIC "${CMAKE_SOURCE_DIR}/Framework")

if(MSVC)
    target_compile_options(HeisenbergGpuResourcePlanning PRIVATE /utf-8)
endif()
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergGpuLifetime STATIC
    ResourceLifetime/ResourceManager.cpp
    ResourceLifetime/InFlightResources.cpp
    ResourceLifetime/DeferredDeletionQueue.cpp
    ResourceLifetime/ExternalImageLease.cpp)
target_include_directories(HeisenbergGpuLifetime PUBLIC "${CMAKE_SOURCE_DIR}/Framework")

add_library(HeisenbergGpuResourceManagement STATIC
    MemoryBudget/BudgetPolicy.cpp
    MemoryBudget/MemoryBudget.cpp
    ResourcePool/ResourcePool.cpp
    RingBuffer/RingBuffer.cpp
    RingBuffer/RingBufferTracker.cpp
    ResourceStreaming/ResourceStreaming.cpp
    ResourceStreaming/ResidencyCache.cpp)
target_link_libraries(HeisenbergGpuResourceManagement PUBLIC HeisenbergGpuResourcePlanning HeisenbergGpuLifetime HeisenbergRenderHardwareInterface)
if(MSVC)
    target_compile_options(HeisenbergGpuLifetime PRIVATE /utf-8)
endif()
