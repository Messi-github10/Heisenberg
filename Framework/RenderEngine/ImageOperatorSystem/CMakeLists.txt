add_library(HeisenbergImageOperatorSystem STATIC
    OperatorPreparation/OperatorPreparation.cpp
    OperatorRequirements/OperatorRequirements.cpp
    OperatorExpansion/ImageOperator.cpp
    OperatorRegistry/OperatorRegistry.cpp
    Operators/BuiltInOperators.cpp
    Operators/Color/Exposure.cpp
    Operators/Color/LogGrade.cpp
    Operators/Filter/GaussianBlur.cpp
    Operators/Blend/NormalBlend.cpp
    Operators/Blend/LayerComposite.cpp
    Operators/Temporal/TemporalDenoise.cpp
)
target_include_directories(HeisenbergImageOperatorSystem PUBLIC "${CMAKE_SOURCE_DIR}/Framework")
target_link_libraries(HeisenbergImageOperatorSystem PUBLIC
    HeisenbergRenderGraphCore
    HeisenbergCommandRecording
)
if(MSVC)
    target_compile_options(HeisenbergImageOperatorSystem PRIVATE /utf-8)
endif()
