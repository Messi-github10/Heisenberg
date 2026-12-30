add_subdirectory(Pool)
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergResourceBudget STATIC
    Budget/ResourceBudget.cpp
    Budget/BudgetPolicy.cpp
    Budget/MemoryBudget.cpp
)
target_link_libraries(HeisenbergResourceBudget PRIVATE Performance)

add_library(HeisenbergGpuLifetime STATIC
    Lifetime/DeferredDeletionQueue.cpp
    Lifetime/ExternalImageLease.cpp
)
target_include_directories(HeisenbergGpuLifetime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")

add_library(HeisenbergGpuResources STATIC
    Pool/ResourcePool.cpp
    Memory/RingBuffer.cpp
    Memory/RingBufferTracker.cpp
    Streaming/ResourceStreaming.cpp
    Streaming/ResidencyCache.cpp
)
target_link_libraries(HeisenbergGpuResources PUBLIC
    HeisenbergGpuResourcePlanning
    HeisenbergGpuLifetime
    HeisenbergResourceBudget
)
if(MSVC)
    target_compile_options(HeisenbergGpuLifetime PRIVATE /utf-8)
    target_compile_options(HeisenbergGpuResources PRIVATE /utf-8)
endif()

add_library(HeisenbergResourceSystem STATIC
    ResourceSystem.cpp
    Device/DeviceManager.cpp
    Device/DeviceSelector.cpp
    Software/CpuBufferPool.cpp
    Monitor/ResourceMonitor.cpp
)
target_link_libraries(HeisenbergResourceSystem
    PUBLIC HeisenbergGpuResources
    PRIVATE Performance HeisenbergResourceBudget HeisenbergUtiles
)
foreach(t HeisenbergResourceSystem HeisenbergResourceBudget)
    target_include_directories(${t} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_compile_definitions(${t} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(${t} PRIVATE /utf-8 /bigobj)
    endif()
endforeach()

if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    # This inventory invalidates the ABI key. It never selects compilation units.
    file(GLOB_RECURSE resource_headers CONFIGURE_DEPENDS "*.hpp")
    heisenberg_track_layout(HEISENBERG_RESOURCE_LAYOUT
        TARGETS HeisenbergResourceSystem HeisenbergResourceBudget
        HEADERS ${resource_headers}
    )
endif()

add_subdirectory(Runtime)
