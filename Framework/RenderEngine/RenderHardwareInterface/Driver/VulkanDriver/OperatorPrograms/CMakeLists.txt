add_library(HeisenbergImageOperatorPrograms STATIC OperatorPrograms.cpp ColorProgram.cpp ProgramReflection.cpp)
find_path(OPERATOR_REFLECT_INCLUDE spirv_cross/spirv_cross.hpp HINTS "$ENV{VULKAN_SDK}/Include" "${VULKAN_SDK_PATH}/Include" REQUIRED)
find_library(OPERATOR_REFLECT_RELEASE NAMES spirv-cross-core HINTS "$ENV{VULKAN_SDK}/Lib" "${VULKAN_SDK_PATH}/Lib" REQUIRED)
find_library(OPERATOR_REFLECT_DEBUG NAMES spirv-cross-cored spirv-cross-core HINTS "$ENV{VULKAN_SDK}/Lib" "${VULKAN_SDK_PATH}/Lib" REQUIRED)
target_include_directories(HeisenbergImageOperatorPrograms SYSTEM PRIVATE "${OPERATOR_REFLECT_INCLUDE}")
target_link_libraries(HeisenbergImageOperatorPrograms PRIVATE heisenberg_shaderc nlohmann_json
    debug "${OPERATOR_REFLECT_DEBUG}" optimized "${OPERATOR_REFLECT_RELEASE}")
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
compile_operator(denoise TemporalDenoise -DFRAMES=5)
compile_operator(preview TemporalDenoise -DFRAMES=3)
