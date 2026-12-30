# Optional reference programs share one out-of-tree MLT build.
set(DECODE_MLT_SOURCE "" CACHE PATH "Optional MLT checkout for DecodeMLT and ExportMLT")
set(DECODE_MLT_BUILD "" CACHE PATH "MLT binary directory for DecodeMLT and ExportMLT")
if(DECODE_MLT_SOURCE AND DECODE_MLT_BUILD)
    find_library(DECODE_MLT_LIBRARY NAMES mlt-7 PATHS "${DECODE_MLT_BUILD}/out/lib" NO_DEFAULT_PATH REQUIRED)
    if(MSVC)
        find_path(DECODE_PTHREAD_INCLUDE pthread.h REQUIRED)
    endif()
    add_library(HeisenbergBenchmarkMLT INTERFACE)
    target_include_directories(HeisenbergBenchmarkMLT INTERFACE ${DECODE_PTHREAD_INCLUDE}
        "${DECODE_MLT_SOURCE}/src" "${DECODE_MLT_BUILD}/src/framework" "${DECODE_MLT_BUILD}/src")
    target_link_libraries(HeisenbergBenchmarkMLT INTERFACE "${DECODE_MLT_LIBRARY}")
endif()

add_subdirectory(Decode)
add_subdirectory(Export)
add_subdirectory(Resources)

# Keep the existing GoogleTest registration and --gtest_filter interface.
target_sources(HeisenbergFrameworkTests PRIVATE Render/color_grade_performance_test.cpp)
