add_library(HeisenbergMultithreadedRendering STATIC
    RenderSnapshot/RenderSnapshotBuilder.cpp
    FrameScheduler/FrameScheduler.cpp
    FrameScheduler/FramePolicy.cpp
    FramePipeline/FramePipeline.cpp
    FramePipeline/FrameStatistics.cpp
    RenderThread/RenderThread.cpp
    RenderThread/FrameBuilder.cpp
    DriverThread/DriverThread.cpp
)
target_link_libraries(HeisenbergMultithreadedRendering PUBLIC
    HeisenbergTimelineSettings nlohmann_json HeisenbergRenderCommandSystem HeisenbergThreadSystem
)
if(MSVC)
    target_compile_options(HeisenbergMultithreadedRendering PRIVATE /bigobj)
endif()
