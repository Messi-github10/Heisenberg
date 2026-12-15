include_guard(GLOBAL)
find_package(Tracy CONFIG REQUIRED PATHS "${CMAKE_CURRENT_LIST_DIR}/windows/lib/cmake/Tracy" NO_DEFAULT_PATH)
set_property(TARGET Tracy::TracyClient PROPERTY MAP_IMPORTED_CONFIG_MINSIZEREL Release)

function(heisenberg_deploy_tracy target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:Tracy::TracyClient>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
endfunction()
