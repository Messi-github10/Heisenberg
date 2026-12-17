add_library(HeisenbergParallelRendering STATIC
    WorkPartitioner/WorkPartitioner.cpp
    ParallelPreparation/ParallelPreparation.cpp
    ParallelPreparation/PassRequirements.cpp
    ParallelCommandBuilder/ParallelCommandBuilder.cpp
    RenderTaskGraph/RenderTaskGraph.cpp
)
target_link_libraries(HeisenbergParallelRendering PUBLIC
    HeisenbergClipAppearance HeisenbergTimelineSettings HeisenbergRenderCommandSystem HeisenbergThreadSystem
)
if(MSVC)
    target_compile_options(HeisenbergParallelRendering PRIVATE /bigobj)
endif()
