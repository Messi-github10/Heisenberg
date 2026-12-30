option(HEISENBERG_ENABLE_PERFORMANCE "Compile Performance instrumentation" OFF)
add_library(Performance STATIC IPerformance.cpp Benchmark.cpp)
target_include_directories(Performance PUBLIC "${CMAKE_SOURCE_DIR}")
target_compile_definitions(Performance PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(Performance PRIVATE psapi)
if(HEISENBERG_ENABLE_PERFORMANCE)
    include("${CMAKE_SOURCE_DIR}/Dependence/Tracy/Tracy.cmake")
    set_property(TARGET Tracy::TracyClient PROPERTY IMPORTED_GLOBAL TRUE)
    add_library(PerformanceTracy STATIC TracyContext.cpp)
    target_link_libraries(PerformanceTracy PRIVATE Tracy::TracyClient volk)
    target_compile_definitions(PerformanceTracy PRIVATE HB_PERFORMANCE_ENABLED NOMINMAX WIN32_LEAN_AND_MEAN)
    target_sources(Performance PRIVATE
        CpuPerformance.cpp
        GpuPerformance.cpp
        MemoryPerformance.cpp
        VideoMemoryPerformance.cpp
    )
    target_link_libraries(Performance PRIVATE PerformanceTracy volk dxgi)
    target_compile_definitions(Performance PUBLIC HB_PERFORMANCE_ENABLED)
endif()
