target_sources(HeisenbergRenderFrontend PRIVATE
    ColorSettings.cpp
    MediaManifest.cpp
    MediaResolver.cpp
    ProjectCodec.cpp
    ProjectFile.cpp
    Timeline.cpp
)

add_library(HeisenbergClipAppearance STATIC
    ClipAppearance.cpp
    BlendMode.cpp
    Interpolation.cpp
)
target_include_directories(HeisenbergClipAppearance PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergClipAppearance PUBLIC nlohmann_json)

add_library(HeisenbergTimelineSettings STATIC TimelineSettings.cpp)
target_include_directories(HeisenbergTimelineSettings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergTimelineSettings PUBLIC ffmpeg)

if(MSVC)
    target_compile_options(HeisenbergClipAppearance PRIVATE /utf-8)
    target_compile_options(HeisenbergTimelineSettings PUBLIC /utf-8)
endif()
