add_library(HeisenbergGpuResourcePlanning STATIC
    TexturePool.cpp
    BufferPool.cpp
)
target_include_directories(HeisenbergGpuResourcePlanning PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
if(MSVC)
    target_compile_options(HeisenbergGpuResourcePlanning PRIVATE /utf-8)
endif()
