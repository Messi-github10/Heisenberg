# Taskflow v4.1.0 (MIT)
find_package(Threads REQUIRED)

add_library(taskflow INTERFACE)
target_include_directories(taskflow INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_compile_features(taskflow INTERFACE cxx_std_20)
target_link_libraries(taskflow INTERFACE Threads::Threads)
