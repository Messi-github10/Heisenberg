# The POST_BUILD runtime and license copies share a destination directory.
# Serialize this directory's link steps so parallel Ninja builds cannot race.
if(CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS framework_test_link=1)
    set(CMAKE_JOB_POOL_LINK framework_test_link)
endif()

include(GoogleTest)

add_executable(HeisenbergRenderGraphCoreTests RenderGraph/RenderGraphCoreTests.cpp)
target_link_libraries(HeisenbergRenderGraphCoreTests PRIVATE HeisenbergRenderGraphCore GTest::gtest_main)
gtest_discover_tests(HeisenbergRenderGraphCoreTests PROPERTIES TIMEOUT 15)

add_subdirectory(ImageOperatorSystem)

add_executable(HeisenbergImageOperatorDeviceTests RenderHardwareInterface/VulkanDriver/ImageOperatorDeviceTests.cpp)
target_link_libraries(HeisenbergImageOperatorDeviceTests PRIVATE
    HeisenbergImageOperatorSystem HeisenbergImageOperatorPrograms HeisenbergRenderGraph
    HeisenbergVulkanDriver GTest::gtest_main)
heisenberg_deploy_runtime(HeisenbergImageOperatorDeviceTests)
gtest_discover_tests(HeisenbergImageOperatorDeviceTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

add_executable(HeisenbergMultithreadedRenderingTests
    MultithreadedRendering/MultithreadedRenderingTests.cpp)
target_link_libraries(HeisenbergMultithreadedRenderingTests PRIVATE
    HeisenbergMultithreadedRendering GTest::gtest_main)
heisenberg_deploy_runtime(HeisenbergMultithreadedRenderingTests)
gtest_discover_tests(HeisenbergMultithreadedRenderingTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

set(test_shader_dir "${VALIDATION_FIXTURES_DIR}/GPUPrograms")
set(command_test_spv "${CMAKE_CURRENT_BINARY_DIR}/command_compute.spv")
heisenberg_compile_shader("${test_shader_dir}/RenderCommandSystem.comp" "${command_test_spv}")
add_custom_target(HeisenbergCommandTestShader DEPENDS "${command_test_spv}")

add_executable(HeisenbergParallelRenderingTests ParallelRendering/ParallelRenderingTests.cpp)
add_dependencies(HeisenbergParallelRenderingTests HeisenbergCommandTestShader)
target_link_libraries(HeisenbergParallelRenderingTests PRIVATE
    HeisenbergMultithreadedRendering GTest::gtest_main)
target_compile_definitions(HeisenbergParallelRenderingTests PRIVATE COMMAND_TEST_SPV="${command_test_spv}")
heisenberg_deploy_runtime(HeisenbergParallelRenderingTests)
gtest_discover_tests(HeisenbergParallelRenderingTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

add_executable(HeisenbergRenderGraphTests RenderGraph/RenderGraphTests.cpp)
add_dependencies(HeisenbergRenderGraphTests HeisenbergCommandTestShader)
target_link_libraries(HeisenbergRenderGraphTests PRIVATE
    HeisenbergMultithreadedRendering GTest::gtest_main)
target_compile_definitions(HeisenbergRenderGraphTests PRIVATE COMMAND_TEST_SPV="${command_test_spv}")
heisenberg_deploy_runtime(HeisenbergRenderGraphTests)
gtest_discover_tests(HeisenbergRenderGraphTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

add_executable(HeisenbergRenderCommandSystemTests RenderCommandSystem/RenderCommandSystemTests.cpp)
target_link_libraries(HeisenbergRenderCommandSystemTests PRIVATE
    HeisenbergRenderCommandSystem HeisenbergGpuResources HeisenbergRenderHardwareInterface HeisenbergRenderGraphCore GTest::gtest_main)
target_compile_definitions(HeisenbergRenderCommandSystemTests PRIVATE COMMAND_TEST_SPV="${command_test_spv}")
add_dependencies(HeisenbergRenderCommandSystemTests HeisenbergCommandTestShader)
heisenberg_deploy_runtime(HeisenbergRenderCommandSystemTests)
gtest_discover_tests(HeisenbergRenderCommandSystemTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

add_executable(HeisenbergGpuResourceManagementTests GpuResourceManagement/GpuResourceManagementTests.cpp)
target_link_libraries(HeisenbergGpuResourceManagementTests PRIVATE HeisenbergGpuResources HeisenbergRenderHardwareInterface HeisenbergRenderGraphCore GTest::gtest_main)
heisenberg_deploy_runtime(HeisenbergGpuResourceManagementTests)
gtest_discover_tests(HeisenbergGpuResourceManagementTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

set(render_hardware_interface_test_spv "${CMAKE_CURRENT_BINARY_DIR}/render_hardware_interface_compute.spv")
heisenberg_compile_shader("${test_shader_dir}/RenderHardwareInterface.comp" "${render_hardware_interface_test_spv}")
add_executable(HeisenbergRenderHardwareInterfaceInteropTests RenderHardwareInterface/VulkanDriver/InteropTests.cpp)
target_link_libraries(HeisenbergRenderHardwareInterfaceInteropTests PRIVATE HeisenbergFramework GTest::gtest_main)
heisenberg_deploy_runtime(HeisenbergRenderHardwareInterfaceInteropTests)
gtest_discover_tests(HeisenbergRenderHardwareInterfaceInteropTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

add_executable(HeisenbergRenderHardwareInterfaceTests RenderHardwareInterface/RenderHardwareInterfaceTests.cpp "${render_hardware_interface_test_spv}")
target_link_libraries(HeisenbergRenderHardwareInterfaceTests PRIVATE HeisenbergRenderHardwareInterface GTest::gtest_main)
target_compile_definitions(HeisenbergRenderHardwareInterfaceTests PRIVATE RENDER_HARDWARE_INTERFACE_TEST_SPV="${render_hardware_interface_test_spv}")
heisenberg_deploy_runtime(HeisenbergRenderHardwareInterfaceTests)
gtest_discover_tests(HeisenbergRenderHardwareInterfaceTests PROPERTIES TIMEOUT 30 FAIL_REGULAR_EXPRESSION "Vulkan validation:")

# Only executables that start a driver need the concrete backend.
foreach(module MultithreadedRendering ParallelRendering RenderGraph RenderCommandSystem GpuResourceManagement RenderHardwareInterface)
    target_link_libraries(Heisenberg${module}Tests PRIVATE HeisenbergVulkanDriver)
endforeach()

add_executable(HeisenbergThreadSystemTests ThreadSystemTests.cpp)
target_link_libraries(HeisenbergThreadSystemTests PRIVATE HeisenbergThreadSystem GTest::gtest_main)
gtest_discover_tests(HeisenbergThreadSystemTests PROPERTIES TIMEOUT 15)

set_source_files_properties(media_source_test.cpp PROPERTIES
    COMPILE_DEFINITIONS "HEISENBERG_TEST_OPEN_GOP=\"${FRAMEWORK_TEST_OPEN_GOP}\";HEISENBERG_TEST_VFR=\"${FRAMEWORK_TEST_VFR}\"")

set_source_files_properties(hdr_test.cpp PROPERTIES COMPILE_DEFINITIONS
    "SDR_DEMO=\"${sdr_demo}\";HDR_FIXTURE=\"${hdr_fixture}\";HDR_PNG=\"${hdr_png}\";HDR_EXR=\"${hdr_exr}\";HLG_FIXTURE=\"${hlg_fixture}\";PQ_MOTION=\"${pq_motion}\"")
add_executable(HeisenbergFrameworkTests
    hdr_test.cpp
    timeline_settings_test.cpp
    video_engine_source_test.cpp
    frame_renderer_test.cpp
    timeline_test.cpp
    editor_test.cpp
    insert_ripple_test.cpp
    render_thread_test.cpp
    media_math_test.cpp
    composition_plan_test.cpp
    audio_mixer_test.cpp
    video_engine_transport_test.cpp
    native_preview_test.cpp
    independent_audio_editor_test.cpp
    multitrack_editor_test.cpp
    group_move_test.cpp
    clip_appearance_test.cpp
    appearance_track_test.cpp
    appearance_authoring_test.cpp
    appearance_transaction_test.cpp
    appearance_edit_continuity_test.cpp
    multitrack_executor_test.cpp
    multitrack_renderer_test.cpp
    composition_geometry_renderer_test.cpp
    blend_renderer_test.cpp
    blend_mode_test.cpp
    mixed_resolution_interop_test.cpp
    multitrack_export_test.cpp
    logger_concurrency_test.cpp
    independent_audio_engine_test.cpp
    export_engine_test.cpp
    export_output_test.cpp
    grade_test.cpp
    encoding_test.cpp
    composition_executor_test.cpp
    media_source_test.cpp
    color_pipeline_test.cpp
    grade_edit_continuity_test.cpp
    grade_renderer_test.cpp
    color_grade_test.cpp
    lut_library_test.cpp
    grade_transaction_test.cpp
    gpu_program_graph_test.cpp
    complete_grade_dag_test.cpp
    color_grade_export_test.cpp
    render_engine_interop_test.cpp
    color_settings_test.cpp
    video_presenter_test.cpp
    placebo_pipeline_test.cpp
    placebo_cache_test.cpp
)
set(effect_fixture_dir "${VALIDATION_FIXTURES_BINARY_DIR}/effects")
configure_file("${VALIDATION_FIXTURES_DIR}/effects.json" "${effect_fixture_dir}/effects.json" COPYONLY)
foreach(shader EffectPass EffectBins EffectLookup EffectSize)
    set(binary "${effect_fixture_dir}/${shader}.spv")
    heisenberg_compile_shader("${test_shader_dir}/${shader}.comp" "${binary}")
    target_sources(HeisenbergFrameworkTests PRIVATE "${binary}")
endforeach()
set_property(SOURCE gpu_program_graph_test.cpp multitrack_renderer_test.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS EFFECT_FIXTURE_DIR="${effect_fixture_dir}")
add_dependencies(HeisenbergFrameworkTests HeisenbergFrameworkTestMedia HeisenbergHdrTestMedia)
target_include_directories(HeisenbergFrameworkTests PRIVATE "${VALIDATION_FIXTURES_DIR}")
target_link_libraries(HeisenbergFrameworkTests PRIVATE
    HeisenbergFramework
    HeisenbergUtiles
    GTest::gtest_main
)
target_compile_definitions(HeisenbergFrameworkTests PRIVATE
    HEISENBERG_TEST_MEDIA="${FRAMEWORK_TEST_MEDIA}"
    HEISENBERG_TEST_MP3="${FRAMEWORK_TEST_MP3}"
    HEISENBERG_TEST_WAV="${FRAMEWORK_TEST_WAV}"
    HEISENBERG_TEST_FLOAT_WAV="${FRAMEWORK_TEST_FLOAT_WAV}"
    HEISENBERG_TEST_AAC="${FRAMEWORK_TEST_AAC}"
    HEISENBERG_TEST_FLAC="${FRAMEWORK_TEST_FLAC}"
    HEISENBERG_TEST_OGG="${FRAMEWORK_TEST_OGG}"
    HEISENBERG_TEST_LONG_AUDIO="${FRAMEWORK_TEST_LONG_AUDIO}"
    HEISENBERG_TEST_COVER_MP3="${FRAMEWORK_TEST_COVER_MP3}"
    HEISENBERG_PLAYLIST_CLIP_A="${FRAMEWORK_TEST_CLIP_A}"
    HEISENBERG_PLAYLIST_CLIP_B="${FRAMEWORK_TEST_CLIP_B}"
    HEISENBERG_TEST_SDR_GRAY="${FRAMEWORK_TEST_SDR_GRAY}"
    HEISENBERG_TEST_MULTIAUDIO="${FRAMEWORK_TEST_MULTIAUDIO}"
    HEISENBERG_TEST_EXECUTOR_LOOKAHEAD="${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}"
    HEISENBERG_TEST_FILTER="${VALIDATION_FIXTURES_DIR}/exposure_acescg.json"
)

if(MSVC)
    target_compile_options(HeisenbergFrameworkTests PRIVATE /utf-8)
endif()

heisenberg_deploy_runtime(HeisenbergFrameworkTests)

gtest_discover_tests(HeisenbergFrameworkTests)

add_executable(HeisenbergResourceSystemTests
    ResourceSystem/DeviceManagerTests.cpp
    ResourceSystem/DeviceRecoveryTests.cpp
    ResourceSystem/DeviceSelectorTests.cpp
    ResourceSystem/CpuBufferPoolTests.cpp
    ResourceSystem/ResourceMonitorTests.cpp
    ResourceSystem/ResourceBudgetTests.cpp
    ResourceSystem/VulkanMemoryAllocatorTests.cpp)
target_link_libraries(HeisenbergResourceSystemTests PRIVATE
    HeisenbergResourceSystem HeisenbergGpuRuntime volk GTest::gtest_main)
target_compile_definitions(HeisenbergResourceSystemTests PRIVATE
    VK_USE_PLATFORM_WIN32_KHR VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 NOMINMAX WIN32_LEAN_AND_MEAN)
heisenberg_deploy_runtime(HeisenbergResourceSystemTests)
gtest_discover_tests(HeisenbergResourceSystemTests PROPERTIES TIMEOUT 30)

add_executable(HeisenbergResourceInteropTests ResourceSystem/DeviceInteropTests.cpp)
add_dependencies(HeisenbergResourceInteropTests HeisenbergFrameworkTestMedia HeisenbergHdrTestMedia HeisenbergResourceTestMedia)
target_include_directories(HeisenbergResourceInteropTests PRIVATE "${VALIDATION_FIXTURES_DIR}")
target_link_libraries(HeisenbergResourceInteropTests PRIVATE HeisenbergFramework GTest::gtest_main)
target_compile_definitions(HeisenbergResourceInteropTests PRIVATE
    HDR_FIXTURE="${hdr_fixture}" HLG_FIXTURE="${hlg_fixture}" PQ_MOTION="${pq_motion}"
    PQ_RAMP="${pq_ramp}"
    RESOURCE_P010="${resource_p010}"
    HEISENBERG_TEST_EXECUTOR_LOOKAHEAD="${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}")
heisenberg_deploy_runtime(HeisenbergResourceInteropTests)
gtest_discover_tests(HeisenbergResourceInteropTests PROPERTIES TIMEOUT 60)
if(MSVC)
    target_compile_options(HeisenbergResourceSystemTests PRIVATE /utf-8)
endif()

# These integration tests inspect native textures and inject backend contexts.
foreach(target HeisenbergFrameworkTests HeisenbergRenderHardwareInterfaceInteropTests HeisenbergResourceInteropTests)
    target_link_libraries(${target} PRIVATE libplacebo volk d3d11 dxgi)
    target_compile_definitions(${target} PRIVATE VK_NO_PROTOTYPES VK_USE_PLATFORM_WIN32_KHR
        VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 NOMINMAX WIN32_LEAN_AND_MEAN)
endforeach()
