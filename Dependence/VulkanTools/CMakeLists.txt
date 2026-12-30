# Host tools for generating and validating the shader bytecode at build time.
foreach(tool IN ITEMS glslangValidator spirv-val)
    set(exe "${CMAKE_CURRENT_LIST_DIR}/windows/bin/${tool}.exe")
    heisenberg_check_sdk_file("${exe}")
    add_executable(Heisenberg::${tool} IMPORTED GLOBAL)
    set_target_properties(Heisenberg::${tool} PROPERTIES IMPORTED_LOCATION "${exe}")
endforeach()
