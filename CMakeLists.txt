cmake_minimum_required(VERSION 3.21)
project(Heisenberg)

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_GENERATOR MATCHES "Ninja")
    include(CMake/MsvcIncludes.cmake)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(CTest)

option(HEISENBERG_IMAGE_OPERATORS_ONLY "Build the device-independent image operators and CPU tests" OFF)
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    set(HEISENBERG_BUILD_UI OFF)
    add_subdirectory(Dependence/nlohmann_json)
else()
    option(HEISENBERG_BUILD_UI "Build the Qt desktop application and its tests" ON)
    include(CMake/DeployRuntime.cmake)
    include(CMake/CompileGPUProgram.cmake)
    add_subdirectory(Dependence)
    add_subdirectory(Utiles)
endif()

add_subdirectory(Framework)

if(HEISENBERG_BUILD_UI)
    # QtGui's optional Vulkan probe would expose system SDK headers to UI code.
    set(CMAKE_DISABLE_FIND_PACKAGE_WrapVulkanHeaders TRUE)
    find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets Concurrent)
    add_subdirectory(App)
endif()

if(BUILD_TESTING)
    include(CMake/GoogleTestDependency.cmake)
    add_subdirectory(Validation)
endif()
