add_subdirectory(EffectGraph)
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

target_sources(HeisenbergRenderFrontend PRIVATE
    CompositionBuilder.cpp
    CompositionExecutor.cpp
    CompositionPlan.cpp
    Decode/DecodeScheduler.cpp
    ExecutionPolicy/ExportExecutionPolicy.cpp
    ExecutionPolicy/PreviewExecutionPolicy.cpp
    FrameRenderer.cpp
    Grade/ColorGrade.cpp
    Grade/GradeCompiler.cpp
    Grade/GradeGpuPrograms.cpp
    Grade/LutLibrary.cpp
    Grade/ParameterSampler.cpp
)
