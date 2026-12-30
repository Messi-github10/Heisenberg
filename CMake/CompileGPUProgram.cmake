# Compile an explicit shader file, including validation-only fixtures.
function(heisenberg_compile_shader shader binary)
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
    heisenberg_compile_shader("${CMAKE_SOURCE_DIR}/Framework/RenderEngine/GPUPrograms/${source}.comp"
        "${binary}" ${ARGN})
    add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" "-DBINARY=${binary}" "-DHEADER=${header}" -P "${embed}"
        DEPENDS "${binary}" "${embed}" VERBATIM)
    target_sources(${target} PRIVATE "${header}")
endfunction()
