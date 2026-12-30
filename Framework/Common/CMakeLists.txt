target_sources(HeisenbergFramework PRIVATE
    ImageFormat.cpp
    VideoDelivery.cpp
)

# VideoFrame's inline constructors also need this in render-only builds.
add_library(HeisenbergVideoMetadata STATIC VideoMetadata.cpp)
target_include_directories(HeisenbergVideoMetadata PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergVideoMetadata PUBLIC ffmpeg)
if(MSVC)
    target_compile_options(HeisenbergVideoMetadata PRIVATE /utf-8)
endif()
