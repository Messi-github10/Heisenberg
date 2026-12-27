add_library(HeisenbergRenderGraphCore STATIC
    TransientAllocator/TransientAllocator.cpp
    GraphBuilder/GraphBuilder.cpp
    DependencyGraph/DependencyGraph.cpp
    GraphCompiler/GraphCompiler.cpp
    GraphCompiler/GraphPlanCache.cpp
    GraphCompiler/ResourceLifetimeAnalysis.cpp
    BarrierPlanner/BarrierPlanner.cpp
    GraphResources/GraphResourcesView.cpp
    GraphExecutor/PassContextView.cpp
)
target_link_libraries(HeisenbergRenderGraphCore PUBLIC HeisenbergGpuResourcePlanning)
if(MSVC)
    target_compile_options(HeisenbergRenderGraphCore PUBLIC /utf-8)
endif()

if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergRenderGraph STATIC
    GraphResources/GraphResources.cpp
    GraphExecutor/PassContext.cpp
    GraphExecutor/GraphExecutor.cpp
)
target_link_libraries(HeisenbergRenderGraph PUBLIC
    HeisenbergRenderGraphCore HeisenbergGpuResources HeisenbergGpuRuntime HeisenbergParallelRendering
)
if(MSVC)
    target_compile_options(HeisenbergRenderGraph PRIVATE /bigobj)
endif()
