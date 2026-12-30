# MSVC 19.5x can emit UTF-8 even on a non-UTF-8 console. CMake's automatic
# decoding then gives Ninja a different /showIncludes prefix and zero deps.
# Probe the actual bytes only for localized toolchains, without changing the
# user's console code page or assuming a particular language pack.
if(MSVC_VERSION LESS 1950 OR CMAKE_CL_SHOWINCLUDES_PREFIX MATCHES "^[ -~]+$")
    return()
endif()

function(heisenberg_detect_include_prefix)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/HeisenbergIncludes")
    file(MAKE_DIRECTORY "${dir}")
    file(WRITE "${dir}/probe.h" "\n")
    file(WRITE "${dir}/probe.cpp" "#include \"probe.h\"\n")
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /Zs probe.cpp
        WORKING_DIRECTORY "${dir}"
        OUTPUT_VARIABLE output
        RESULT_VARIABLE result
        ENCODING NONE
    )
    if(result EQUAL 0 AND output MATCHES "(^|\n)([^\r\n]+: +)[A-Za-z]:[^\r\n]+probe[.]h")
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}" PARENT_SCOPE)
    endif()
endfunction()

heisenberg_detect_include_prefix()
