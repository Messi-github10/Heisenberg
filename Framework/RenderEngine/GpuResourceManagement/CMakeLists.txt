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
    ResourcePool/TexturePool.cpp
    ResourcePool/BufferPool.cpp
    RingBuffer/RingBuffer.cpp
    RingBuffer/RingBufferTracker.cpp
    ResourceStreaming/ResourceStreaming.cpp
    ResourceStreaming/ResidencyCache.cpp
    TransientAllocator/TransientAllocator.cpp)
target_link_libraries(HeisenbergGpuResourceManagement PUBLIC HeisenbergGpuLifetime HeisenbergRenderHardwareInterface)
if(MSVC)
    target_compile_options(HeisenbergGpuLifetime PRIVATE /utf-8)
endif()
