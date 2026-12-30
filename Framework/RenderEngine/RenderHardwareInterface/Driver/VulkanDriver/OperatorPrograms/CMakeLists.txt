add_library(HeisenbergImageOperatorPrograms STATIC
    OperatorPrograms.cpp
    ColorProgram.cpp
    ProgramReflection.cpp
)
target_link_libraries(HeisenbergImageOperatorPrograms PRIVATE
    heisenberg_shaderc
    Heisenberg::SpirvCrossCore
    nlohmann_json
)
target_include_directories(HeisenbergImageOperatorPrograms PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/Framework"
)
if(MSVC)
    target_compile_options(HeisenbergImageOperatorPrograms PRIVATE /utf-8)
endif()

function(compile_operator name source)
    heisenberg_embed_shader(HeisenbergImageOperatorPrograms "${name}" "Operators/${source}" ${ARGN})
endfunction()

compile_operator(compositeKernel Composite)
compile_operator(clearKernel Clear)
compile_operator(copy16 CopyImage -DOUTPUT_FORMAT=rgba16f)
compile_operator(copy32 CopyImage -DOUTPUT_FORMAT=rgba32f)
compile_operator(maskKernel Mask)
compile_operator(resizeKernel Resize)
compile_operator(exposure Exposure)
compile_operator(contrast LogGrade -DCONTRAST)
compile_operator(saturation LogGrade)
compile_operator(blur GaussianBlur)
compile_operator(blend NormalBlend)
compile_operator(interpolate NormalBlend -DINTERPOLATE)
compile_operator(denoise TemporalDenoise -DFRAMES=5)
compile_operator(preview TemporalDenoise -DFRAMES=3)
