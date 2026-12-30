set(sdk "${CMAKE_CURRENT_LIST_DIR}/windows")
set(release_lib "${sdk}/lib/spirv-cross-core.lib")
set(debug_lib "${sdk}/debug/lib/spirv-cross-cored.lib")
heisenberg_check_sdk_file("${sdk}/include/spirv_cross/spirv_cross.hpp")
heisenberg_check_sdk_file("${release_lib}")
heisenberg_check_sdk_file("${debug_lib}")

add_library(Heisenberg::SpirvCrossCore STATIC IMPORTED GLOBAL)
set_target_properties(Heisenberg::SpirvCrossCore PROPERTIES
    IMPORTED_CONFIGURATIONS "DEBUG;RELEASE"
    IMPORTED_LOCATION "${release_lib}"
    IMPORTED_LOCATION_DEBUG "${debug_lib}"
    IMPORTED_LOCATION_RELEASE "${release_lib}"
    MAP_IMPORTED_CONFIG_RELWITHDEBINFO RELEASE
    MAP_IMPORTED_CONFIG_MINSIZEREL RELEASE
    INTERFACE_INCLUDE_DIRECTORIES "${sdk}/include"
    HEISENBERG_LICENSE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/licenses"
)
