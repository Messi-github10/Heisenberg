add_library(HeisenbergThreadSystem STATIC
    DedicatedThread/DedicatedThread.cpp
    JobSystem/JobAdmission.cpp
    JobSystem/JobHandle.cpp
    JobSystem/JobSystem.cpp
    ThreadConfig/ThreadConfig.cpp
    ThreadManager/ThreadManager.cpp
    ThreadManager/ThreadRegistry.cpp
)
target_include_directories(HeisenbergThreadSystem PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(HeisenbergThreadSystem PUBLIC taskflow)
if(MSVC)
    target_compile_options(HeisenbergThreadSystem PUBLIC /utf-8)
endif()
