# Sources are relative to GPUPrograms. Generated files stay in the caller's build directory.
function(heisenberg_compile_shader source binary)
    set(shader "${CMAKE_SOURCE_DIR}/Framework/RenderEngine/GPUPrograms/${source}.comp")
    add_custom_command(OUTPUT "${binary}"
        COMMAND Heisenberg::glslangValidator -V --target-env vulkan1.2 ${ARGN} "${shader}" -o "${binary}"
        COMMAND Heisenberg::spirv-val --target-env vulkan1.2 "${binary}"
        DEPENDS "${shader}" Heisenberg::glslangValidator Heisenberg::spirv-val
        VERBATIM
    )
endfunction()

function(heisenberg_embed_shader target name source)
    set(binary "${CMAKE_CURRENT_BINARY_DIR}/${name}.spv")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}.inc")
    set(embed "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/EmbedGPUProgram.cmake")
    heisenberg_compile_shader("${source}" "${binary}" ${ARGN})
    add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" "-DBINARY=${binary}" "-DHEADER=${header}" -P "${embed}"
        DEPENDS "${binary}" "${embed}" VERBATIM)
    target_sources(${target} PRIVATE "${header}")
endfunction()
