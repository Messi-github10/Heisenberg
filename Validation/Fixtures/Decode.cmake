# Shared by the executor tests and the standalone decode benchmark.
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
    DEPENDS "${CMAKE_CURRENT_LIST_FILE}" "${FFMPEG_EXE}"
    COMMENT "Generating 10-second B-frame media for executor lookahead regression"
    VERBATIM
)
add_custom_target(HeisenbergDecodeFixture DEPENDS "${FRAMEWORK_TEST_EXECUTOR_LOOKAHEAD}")
