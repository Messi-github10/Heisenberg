add_executable(ResourcePlayback EXCLUDE_FROM_ALL ResourcePlayback.cpp)
target_link_libraries(ResourcePlayback PRIVATE HeisenbergFramework)
heisenberg_deploy_runtime(ResourcePlayback)

add_executable(ResourceBenchmark EXCLUDE_FROM_ALL ResourceSystem.cpp)
target_link_libraries(ResourceBenchmark PRIVATE HeisenbergGpuRuntime)
heisenberg_deploy_runtime(ResourceBenchmark)

add_executable(ExportBenchmark EXCLUDE_FROM_ALL Export/ExportBenchmark.cpp)
target_link_libraries(ExportBenchmark PRIVATE HeisenbergFramework)
heisenberg_deploy_runtime(ExportBenchmark)

add_executable(DecodeBenchmark EXCLUDE_FROM_ALL DecodeBenchmark.cpp)
target_link_libraries(DecodeBenchmark PRIVATE HeisenbergFramework d3d12 d3d11 dxgi)
target_compile_definitions(DecodeBenchmark PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
heisenberg_deploy_runtime(DecodeBenchmark)

# Point at an out-of-tree MLT build. No MLT dependency enters the application.
set(DECODE_MLT_SOURCE "" CACHE PATH "Optional MLT checkout for DecodeMLT")
set(DECODE_MLT_BUILD "" CACHE PATH "MLT binary directory for DecodeMLT")
if(DECODE_MLT_SOURCE AND DECODE_MLT_BUILD)
    find_library(DECODE_MLT_LIBRARY NAMES mlt-7 PATHS "${DECODE_MLT_BUILD}/out/lib" NO_DEFAULT_PATH REQUIRED)
    if(MSVC)
        find_path(DECODE_PTHREAD_INCLUDE pthread.h REQUIRED)
    endif()
    add_executable(DecodeMLT EXCLUDE_FROM_ALL DecodeMLT.cpp)
    target_include_directories(DecodeMLT PRIVATE ${DECODE_PTHREAD_INCLUDE} "${DECODE_MLT_SOURCE}/src"
        "${DECODE_MLT_BUILD}/src/framework" "${DECODE_MLT_BUILD}/src")
    target_link_libraries(DecodeMLT PRIVATE "${DECODE_MLT_LIBRARY}")
    add_executable(ExportMLT EXCLUDE_FROM_ALL Export/MltExportAdapter.cpp)
    target_include_directories(ExportMLT PRIVATE ${DECODE_PTHREAD_INCLUDE} "${DECODE_MLT_SOURCE}/src"
        "${DECODE_MLT_BUILD}/src/framework" "${DECODE_MLT_BUILD}/src")
    target_link_libraries(ExportMLT PRIVATE "${DECODE_MLT_LIBRARY}")
endif()

add_executable(PerformanceTest Test.cpp)
target_link_libraries(PerformanceTest PRIVATE Performance GTest::gtest)
add_test(NAME Performance.Inactive COMMAND PerformanceTest)
add_test(NAME Performance.Interface COMMAND PerformanceTest --interface)
if(NOT HEISENBERG_ENABLE_PERFORMANCE)
    add_test(NAME Performance.DisabledRequest COMMAND PerformanceTest --PerformanceAnalyze)
    set_tests_properties(Performance.DisabledRequest PROPERTIES WILL_FAIL TRUE)
    return()
endif()

# Use the same Tracy revision as Dependence/Tracy. Allow a local checkout for offline builds.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)
FetchContent_Declare(PPQSort
    URL https://codeload.github.com/GabTux/PPQSort/tar.gz/refs/tags/v1.0.6
    URL_HASH SHA256=12d9c05363fa3d36f4916a78f1c7e237748dfe111ef44b8b7a7ca0f3edad44da
    SOURCE_SUBDIR include)
FetchContent_MakeAvailable(PPQSort)
add_library(PPQSort INTERFACE)
add_library(PPQSort::PPQSort ALIAS PPQSort)
# Mirror Tracy's semaphore fix without changing the external checkout.
set(pool_header ppqsort/parallel/cpp/thread_pool.h)
file(COPY "${ppqsort_SOURCE_DIR}/include/" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/patched"
    PATTERN "thread_pool.h" EXCLUDE)
file(READ "${ppqsort_SOURCE_DIR}/include/${pool_header}" pool)
string(REPLACE "std::binary_semaphore threads_done_semaphore_" "std::counting_semaphore<> threads_done_semaphore_" pool "${pool}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/patched/${pool_header}" CONTENT "${pool}")
target_include_directories(PPQSort INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/patched")
FetchContent_Declare(tracy_tools
    URL https://codeload.github.com/wolfpld/tracy/tar.gz/2388205c734a67141f124e3c68e8f0eb5793432e
    SOURCE_SUBDIR capture)
set(NO_ISA_EXTENSIONS ON CACHE BOOL "Portable capture tools")
set(NO_LTO ON CACHE BOOL "Avoid toolchain-specific IPO")
# Tracy excludes zstd's executables from the build. Keep their tests out of CTest too.
set(ZSTD_BUILD_TESTS OFF)
# The capture target doesn't use the GUI's json dependency. Reuse the bundled headers.
set(CPM_json_SOURCE "${CMAKE_SOURCE_DIR}/Dependence/nlohmann_json/include")
FetchContent_MakeAvailable(tracy_tools)
set_target_properties(tracy-capture-daemon PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_executable(PerformanceVerify Verify.cpp)
target_link_libraries(PerformanceVerify PRIVATE TracyServer)
add_executable(PerformanceCaptureStub CaptureStub.cpp)
add_dependencies(PerformanceTest PerformanceCaptureStub)
target_sources(PerformanceTest PRIVATE
    Vulkan.cpp
    Registry.cpp
    Lifecycle.cpp
)
add_test(NAME Performance.Registry COMMAND PerformanceTest --registry)
foreach(scenario GpuScopeLifetime DuplicateInitialization CaptureConnectionTimeout
                 CaptureDisconnected SaveFailure)
    add_test(NAME Performance.${scenario} COMMAND PerformanceTest --gtest_filter=Performance.${scenario})
    set_tests_properties(Performance.${scenario} PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
endforeach()
target_link_libraries(PerformanceTest PRIVATE volk)
heisenberg_deploy_tracy(PerformanceTest)
add_dependencies(PerformanceTest tracy-capture PerformanceVerify)
add_custom_command(TARGET PerformanceTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tracy-capture>" "$<TARGET_FILE_DIR:PerformanceTest>"
    VERBATIM)

foreach(mode cpu gpu all)
    add_test(NAME Performance.${mode} COMMAND ${CMAKE_COMMAND}
        "-DTEST=$<TARGET_FILE:PerformanceTest>" "-DVERIFY=$<TARGET_FILE:PerformanceVerify>"
        -DMODE=${mode} -P "${CMAKE_CURRENT_SOURCE_DIR}/Capture.cmake")
    set_tests_properties(Performance.${mode} PROPERTIES TIMEOUT 80 RUN_SERIAL TRUE
        SKIP_REGULAR_EXPRESSION "GPU unavailable")
endforeach()
foreach(reason missing timeout bad-output existing-output)
    add_test(NAME Performance.${reason} COMMAND PerformanceTest --PerformanceAnalyze
        --${reason} "--out=${CMAKE_CURRENT_BINARY_DIR}/${reason}.tracy")
    set_tests_properties(Performance.${reason} PROPERTIES TIMEOUT 20)
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/bad-output.tracy" "existing file")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/existing-output.tracy" "existing file")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/invalid.tracy" "invalid capture")
add_test(NAME Performance.InvalidFile COMMAND PerformanceVerify invalid.tracy cpu)
set_tests_properties(Performance.InvalidFile PROPERTIES WILL_FAIL TRUE TIMEOUT 10)
