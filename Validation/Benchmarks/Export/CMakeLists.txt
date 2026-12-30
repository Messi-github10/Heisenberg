add_executable(ExportBenchmark EXCLUDE_FROM_ALL ExportBenchmark.cpp)
target_link_libraries(ExportBenchmark PRIVATE HeisenbergFramework)
heisenberg_deploy_runtime(ExportBenchmark)

if(TARGET HeisenbergBenchmarkMLT)
    add_executable(ExportMLT EXCLUDE_FROM_ALL MltExportAdapter.cpp)
    target_link_libraries(ExportMLT PRIVATE HeisenbergBenchmarkMLT)
endif()
