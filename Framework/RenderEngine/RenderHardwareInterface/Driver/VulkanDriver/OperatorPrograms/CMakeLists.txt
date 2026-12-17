add_library(HeisenbergImageOperatorPrograms STATIC OperatorPrograms.cpp)
target_include_directories(HeisenbergImageOperatorPrograms PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/Framework")

function(compile_operator name source)
    set(binary "${CMAKE_CURRENT_BINARY_DIR}/${name}.spv")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}.inc")
    add_custom_command(OUTPUT "${header}" BYPRODUCTS "${binary}"
        COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.2 ${ARGN}
            "${CMAKE_CURRENT_SOURCE_DIR}/${source}.comp" -o "${binary}"
        COMMAND "${SPIRV_VAL}" --target-env vulkan1.2 "${binary}"
        COMMAND "${CMAKE_COMMAND}" "-DBINARY=${binary}" "-DHEADER=${header}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Embed.cmake"
        DEPENDS "${source}.comp" Embed.cmake VERBATIM)
    target_sources(HeisenbergImageOperatorPrograms PRIVATE "${header}")
endfunction()

compile_operator(exposure Exposure)
compile_operator(blur GaussianBlur)
compile_operator(blend NormalBlend)
compile_operator(denoise TemporalDenoise -DFRAMES=5)
compile_operator(preview TemporalDenoise -DFRAMES=3)
