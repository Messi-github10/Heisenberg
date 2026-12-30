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

include("${CMAKE_SOURCE_DIR}/CMake/CompileGPUProgram.cmake")
set(command_test_spv "${CMAKE_CURRENT_BINARY_DIR}/command_compute.spv")
heisenberg_compile_shader(Tests/RenderCommandSystem "${command_test_spv}")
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
heisenberg_compile_shader(Tests/RenderHardwareInterface "${render_hardware_interface_test_spv}")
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

set(FFMPEG_EXE "${CMAKE_SOURCE_DIR}/Dependence/FFmpeg/windows/bin/ffmpeg.exe")
set(FRAMEWORK_TEST_MEDIA_DIR "${CMAKE_CURRENT_BINARY_DIR}/media")

set(FRAMEWORK_TEST_MEDIA
    "${FRAMEWORK_TEST_MEDIA_DIR}/producer.mp4")
set(FRAMEWORK_TEST_CLIP_A
    "${FRAMEWORK_TEST_MEDIA_DIR}/playlist_clip_a.mp4")
set(FRAMEWORK_TEST_CLIP_B
    "${FRAMEWORK_TEST_MEDIA_DIR}/playlist_clip_b.mp4")
set(FRAMEWORK_TEST_SDR_GRAY
    "${FRAMEWORK_TEST_MEDIA_DIR}/sdr_gray_patches.mp4")
set(FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD
    "${FRAMEWORK_TEST_MEDIA_DIR}/executor_24fps_bframes_10s.mp4")
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i testsrc2=size=160x90:rate=24:duration=10
            -f lavfi -i sine=frequency=613:sample_rate=44100:duration=10
            -t 10 -pix_fmt yuv420p -c:v libx264 -preset ultrafast -bf 2 -g 48
            -c:a aac -b:a 96k
            "${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}"
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}"
    COMMENT "Generating 10-second B-frame media for executor lookahead regression"
    VERBATIM
)
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_SDR_GRAY}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i "nullsrc=s=160x120:r=24:d=0.25,format=yuv420p,geq=lum='if(lt(X,20),16,if(lt(X,40),24,if(lt(X,60),40,if(lt(X,80),64,if(lt(X,100),96,if(lt(X,120),128,if(lt(X,140),192,235)))))))':cb=128:cr=128,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709"
            -c:v libx264 -crf 0 -preset ultrafast
            -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv
            -bsf:v h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1
            "${FRAMEWORK_TEST_SDR_GRAY}"
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}"
    COMMENT "Generating tagged SDR gray patches for appearance regression"
    VERBATIM
)

add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_MEDIA}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}"
            -y -hide_banner -loglevel error
            -f lavfi -i testsrc=size=320x240:rate=24:duration=1
            -f lavfi -i sine=frequency=440:sample_rate=48000:duration=1
            -pix_fmt yuv420p -c:v libx264 -preset ultrafast -c:a aac
            "${FRAMEWORK_TEST_MEDIA}"
    COMMENT "Generating Framework producer test media"
    VERBATIM
)
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_CLIP_A}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}"
            -y -hide_banner -loglevel error
            -f lavfi -i testsrc=size=320x240:rate=24:duration=1
            -f lavfi -i sine=frequency=440:sample_rate=48000:duration=1
            -pix_fmt yuv420p -c:v libx264 -preset ultrafast -c:a aac
            "${FRAMEWORK_TEST_CLIP_A}"
    COMMENT "Generating Framework playlist clip A"
    VERBATIM
)
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_CLIP_B}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}"
            -y -hide_banner -loglevel error
            -f lavfi -i testsrc=size=160x120:rate=24:duration=1
            -f lavfi -i sine=frequency=880:sample_rate=48000:duration=1
            -pix_fmt yuv420p -c:v libx264 -preset ultrafast -c:a aac
            "${FRAMEWORK_TEST_CLIP_B}"
    COMMENT "Generating Framework playlist clip B"
    VERBATIM
)

set(FRAMEWORK_TEST_MP3 "${FRAMEWORK_TEST_MEDIA_DIR}/audio_44100_mono.mp3")
set(FRAMEWORK_TEST_WAV "${FRAMEWORK_TEST_MEDIA_DIR}/audio_44100_mono.wav")
set(FRAMEWORK_TEST_FLOAT_WAV "${FRAMEWORK_TEST_MEDIA_DIR}/audio_float.wav")
set(FRAMEWORK_TEST_AAC "${FRAMEWORK_TEST_MEDIA_DIR}/audio_aac.m4a")
set(FRAMEWORK_TEST_FLAC "${FRAMEWORK_TEST_MEDIA_DIR}/audio_flac.flac")
set(FRAMEWORK_TEST_OGG "${FRAMEWORK_TEST_MEDIA_DIR}/audio_vorbis.ogg")
set(FRAMEWORK_TEST_LONG_AUDIO "${FRAMEWORK_TEST_MEDIA_DIR}/audio_long.wav")
set(FRAMEWORK_TEST_COVER "${FRAMEWORK_TEST_MEDIA_DIR}/audio_cover.jpg")
set(FRAMEWORK_TEST_COVER_MP3 "${FRAMEWORK_TEST_MEDIA_DIR}/audio_cover.mp3")

function(add_audio_fixture output codec sample_rate channels duration)
    add_custom_command(
        OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
        COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
                -f lavfi -i "sine=frequency=880:sample_rate=${sample_rate}:duration=${duration}"
                -ac "${channels}" -c:a "${codec}" "${output}"
        VERBATIM
    )
endfunction()
add_audio_fixture("${FRAMEWORK_TEST_MP3}" libmp3lame 44100 1 1.3)
add_audio_fixture("${FRAMEWORK_TEST_WAV}" pcm_s16le 44100 1 1.3)
add_audio_fixture("${FRAMEWORK_TEST_FLOAT_WAV}" pcm_f32le 48000 2 1.3)
add_audio_fixture("${FRAMEWORK_TEST_AAC}" aac 48000 2 1.3)
add_audio_fixture("${FRAMEWORK_TEST_FLAC}" flac 44100 1 1.3)
add_audio_fixture("${FRAMEWORK_TEST_OGG}" libvorbis 44100 1 1.3)
add_audio_fixture("${FRAMEWORK_TEST_LONG_AUDIO}" pcm_s16le 48000 2 3)
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_COVER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i color=c=blue:s=64x64 -frames:v 1 -update 1 "${FRAMEWORK_TEST_COVER}"
    VERBATIM
)
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_COVER_MP3}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -i "${FRAMEWORK_TEST_MP3}" -i "${FRAMEWORK_TEST_COVER}"
            -map 0:a -map 1:v -c copy -id3v2_version 3
            -disposition:v attached_pic "${FRAMEWORK_TEST_COVER_MP3}"
    DEPENDS "${FRAMEWORK_TEST_MP3}" "${FRAMEWORK_TEST_COVER}"
    VERBATIM
)

set(FRAMEWORK_TEST_MULTIAUDIO "${FRAMEWORK_TEST_MEDIA_DIR}/multi_audio.mov")
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_MULTIAUDIO}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i testsrc2=size=160x90:rate=24:duration=2
            -f lavfi -i sine=frequency=440:sample_rate=48000:duration=2
            -itsoffset 0.12 -f lavfi -i sine=frequency=880:sample_rate=44100:duration=1
            -map 0:v -map 1:a -map 2:a -c:v mpeg4 -c:a pcm_s16le
            -movflags +faststart -disposition:a:0 0 -disposition:a:1 default "${FRAMEWORK_TEST_MULTIAUDIO}"
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)

set(FRAMEWORK_TEST_VFR "${FRAMEWORK_TEST_MEDIA_DIR}/vfr.mov")
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_VFR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i testsrc2=size=160x90:rate=24:duration=3
            -f lavfi -i sine=frequency=880:sample_rate=48000:duration=2
            -vf "select='not(eq(mod(n,4),1))',setpts=PTS+2/TB" -af "asetpts=PTS+2.12/TB"
            -fps_mode vfr -c:v libx264 -pix_fmt yuv420p -bf 3 -g 18 -c:a pcm_s16le
            "${FRAMEWORK_TEST_VFR}"
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
set(FRAMEWORK_TEST_OPEN_GOP "${FRAMEWORK_TEST_MEDIA_DIR}/open-gop.mp4")
add_custom_command(
    OUTPUT "${FRAMEWORK_TEST_OPEN_GOP}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
            -f lavfi -i testsrc2=size=160x90:rate=24:duration=10
            -pix_fmt yuv420p -c:v libx264 -g 48 -bf 5
            -x264-params open-gop=1:b-pyramid=normal:scenecut=0
            "${FRAMEWORK_TEST_OPEN_GOP}"
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
set_source_files_properties(media_source_test.cpp PROPERTIES
    COMPILE_DEFINITIONS "HEISENBERG_TEST_OPEN_GOP=\"${FRAMEWORK_TEST_OPEN_GOP}\";HEISENBERG_TEST_VFR=\"${FRAMEWORK_TEST_VFR}\"")

add_custom_target(HeisenbergFrameworkTestMedia
    DEPENDS
        "${FRAMEWORK_TEST_OPEN_GOP}"
        "${FRAMEWORK_TEST_VFR}"
        "${FRAMEWORK_TEST_MULTIAUDIO}"
        "${FRAMEWORK_TEST_MP3}"
        "${FRAMEWORK_TEST_WAV}"
        "${FRAMEWORK_TEST_FLOAT_WAV}"
        "${FRAMEWORK_TEST_AAC}"
        "${FRAMEWORK_TEST_FLAC}"
        "${FRAMEWORK_TEST_OGG}"
        "${FRAMEWORK_TEST_LONG_AUDIO}"
        "${FRAMEWORK_TEST_COVER_MP3}"
        "${FRAMEWORK_TEST_MEDIA}"
        "${FRAMEWORK_TEST_CLIP_A}"
        "${FRAMEWORK_TEST_CLIP_B}"
        "${FRAMEWORK_TEST_SDR_GRAY}"
        "${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}")

set(hdr_fixture "${FRAMEWORK_TEST_MEDIA_DIR}/hdr-stairs.mp4")
add_custom_command(OUTPUT "${hdr_fixture}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "nullsrc=s=320x192:r=24:d=0.25,format=yuv420p10le,geq=lum='64+floor(X/40)*120':cb=512:cr=512"
        -color_range tv -color_primaries bt2020 -colorspace bt2020nc -color_trc smpte2084
        -c:v libx265 -preset ultrafast -x265-params lossless=1:log-level=error:pools=2:colorprim=9:transfer=16:colormatrix=9:range=limited "${hdr_fixture}"
    VERBATIM)
# The historical lossless x264 color reference is High 4:4:4 Predictive.
# Transcode losslessly for the portable demo so all video tracks can use D3D11VA.
set(sdr_demo "${FRAMEWORK_TEST_MEDIA_DIR}/sdr-main-320.mp4")
add_custom_command(OUTPUT "${sdr_demo}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -i "${FRAMEWORK_TEST_SDR_GRAY}"
        -map 0:v:0 -vf scale=320:240:flags=neighbor -c:v libx265 -preset ultrafast
        -x265-params lossless=1:log-level=error:pools=2:colorprim=1:transfer=1:colormatrix=1:range=limited "${sdr_demo}"
    DEPENDS "${FRAMEWORK_TEST_SDR_GRAY}"
    VERBATIM)
set(pq_ramp "${FRAMEWORK_TEST_MEDIA_DIR}/pq-ramp.mp4")
add_custom_command(OUTPUT "${pq_ramp}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "nullsrc=s=896x192:r=24:d=0.25,format=yuv420p10le,geq=lum='64+min(X,876)':cb=512:cr=512,setparams=range=limited:color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc"
        -c:v libx265 -preset ultrafast -x265-params lossless=1:log-level=error:pools=2:colorprim=9:transfer=16:colormatrix=9:range=limited "${pq_ramp}"
    VERBATIM)
set(hdr_png "${FRAMEWORK_TEST_MEDIA_DIR}/graphic.png")
set(hdr_exr "${FRAMEWORK_TEST_MEDIA_DIR}/scene.exr")
set(hlg_fixture "${FRAMEWORK_TEST_MEDIA_DIR}/hlg-stairs.mp4")
set(pq_motion "${FRAMEWORK_TEST_MEDIA_DIR}/pq-motion.mp4")
add_custom_command(OUTPUT "${hdr_png}" "${hdr_exr}" "${hlg_fixture}" "${pq_motion}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "color=c=white@0.5:s=96x64,format=rgba" -frames:v 1 -update 1 -c:v png "${hdr_png}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "nullsrc=s=96x64,format=gbrpf32le,geq=r='1.5':g='0.5':b='-0.25'" -frames:v 1 -update 1 -c:v exr "${hdr_exr}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "nullsrc=s=320x192:r=24:d=0.25,format=yuv420p10le,geq=lum='64+floor(X/40)*120':cb='512+if(gte(Y,32),0,60)':cr='512-if(gte(Y,32),0,48)',setparams=range=limited:color_primaries=bt2020:color_trc=arib-std-b67:colorspace=bt2020nc"
        -c:v libx265 -preset ultrafast -x265-params lossless=1:log-level=error:pools=2:colorprim=9:transfer=18:colormatrix=9:range=limited "${hlg_fixture}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error -f lavfi
        -i "nullsrc=s=320x192:r=24:d=0.25,format=yuv420p10le,geq=lum='384+N*64':cb=512:cr=512"
        -color_range tv -color_primaries bt2020 -colorspace bt2020nc -color_trc smpte2084
        -c:v libx265 -preset ultrafast -x265-params lossless=1:log-level=error:pools=2:keyint=24:bframes=0:colorprim=9:transfer=16:colormatrix=9:range=limited "${pq_motion}"
    VERBATIM)
set_source_files_properties(hdr_test.cpp PROPERTIES COMPILE_DEFINITIONS
    "SDR_DEMO=\"${sdr_demo}\";HDR_FIXTURE=\"${hdr_fixture}\";HDR_PNG=\"${hdr_png}\";HDR_EXR=\"${hdr_exr}\";HLG_FIXTURE=\"${hlg_fixture}\";PQ_MOTION=\"${pq_motion}\"")
add_executable(HeisenbergFrameworkTests
    hdr_test.cpp "${sdr_demo}" "${hdr_fixture}" "${hdr_png}" "${hdr_exr}" "${hlg_fixture}" "${pq_motion}"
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
    color_grade_performance_test.cpp
    render_engine_interop_test.cpp
    color_settings_test.cpp
    video_presenter_test.cpp
    placebo_pipeline_test.cpp
    placebo_cache_test.cpp
)
set(effect_fixture_dir "${CMAKE_CURRENT_BINARY_DIR}/effects")
configure_file(fixtures/effects.json "${effect_fixture_dir}/effects.json" COPYONLY)
foreach(shader EffectPass EffectBins EffectLookup EffectSize)
    set(binary "${effect_fixture_dir}/${shader}.spv")
    heisenberg_compile_shader("Tests/${shader}" "${binary}")
    target_sources(HeisenbergFrameworkTests PRIVATE "${binary}")
endforeach()
set_property(SOURCE gpu_program_graph_test.cpp multitrack_renderer_test.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS EFFECT_FIXTURE_DIR="${effect_fixture_dir}")
add_dependencies(HeisenbergFrameworkTests HeisenbergFrameworkTestMedia)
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
    HEISENBERG_TEST_FILTER="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/exposure_acescg.json"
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

set(resource_p010 "${FRAMEWORK_TEST_MEDIA_DIR}/resource-10bit.mp4")
add_custom_command(OUTPUT "${resource_p010}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${FRAMEWORK_TEST_MEDIA_DIR}"
    COMMAND "${FFMPEG_EXE}" -y -hide_banner -loglevel error
        -f lavfi -i testsrc2=size=320x192:rate=24:duration=2
        -pix_fmt yuv420p10le -c:v libx265 -preset ultrafast
        -x265-params log-level=error:pools=2 "${resource_p010}"
    VERBATIM)
add_executable(HeisenbergResourceInteropTests ResourceSystem/DeviceInteropTests.cpp "${pq_ramp}" "${resource_p010}" "${hdr_fixture}" "${hlg_fixture}" "${pq_motion}")
add_dependencies(HeisenbergResourceInteropTests HeisenbergFrameworkTestMedia)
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
