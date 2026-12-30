include(GoogleTest)

add_executable(HeisenbergEditorUiTests
    media_pool_test.cpp
    timeline_interaction_test.cpp
    color_export_ui_test.cpp
    color_grade_ui_test.cpp
    color_grade_panel_test.cpp
    source_range_test.cpp
    insert_ripple_ui_test.cpp
    source_edit_workflow_test.cpp
    multitrack_ui_test.cpp
    multi_selection_ui_test.cpp
    clip_appearance_ui_test.cpp
    clip_properties_panel_test.cpp
    appearance_marker_ui_test.cpp
    clip_properties_workflow_test.cpp
    auto_track_drop_test.cpp
)
set_target_properties(HeisenbergEditorUiTests PROPERTIES
    AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/App"
)
add_dependencies(HeisenbergEditorUiTests MainApp HeisenbergFrameworkTestMedia)
target_link_libraries(HeisenbergEditorUiTests PRIVATE
    HeisenbergEditorUi
    GTest::gtest
)
target_compile_definitions(HeisenbergEditorUiTests PRIVATE
    HEISENBERG_TEST_MEDIA="${CMAKE_BINARY_DIR}/Tests/Framework/media/playlist_clip_a.mp4"
    HEISENBERG_TEST_MP3="${CMAKE_BINARY_DIR}/Tests/Framework/media/audio_44100_mono.mp3"
    HEISENBERG_TEST_WAV="${CMAKE_BINARY_DIR}/Tests/Framework/media/audio_44100_mono.wav"
    HEISENBERG_TEST_LONG_AUDIO="${CMAKE_BINARY_DIR}/Tests/Framework/media/audio_long.wav"
    HEISENBERG_TEST_COVER_MP3="${CMAKE_BINARY_DIR}/Tests/Framework/media/audio_cover.mp3")
if(MSVC)
    target_compile_options(HeisenbergEditorUiTests PRIVATE /utf-8)
endif()
if(WIN32)
    if(NOT TARGET Qt6::QOffscreenIntegrationPlugin)
        message(FATAL_ERROR "The Qt offscreen platform plugin is required by the UI tests.")
    endif()
    add_custom_command(TARGET HeisenbergEditorUiTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:HeisenbergEditorUiTests>/platforms"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>"
            "$<TARGET_FILE_DIR:HeisenbergEditorUiTests>/platforms"
        VERBATIM
    )
endif()
gtest_discover_tests(HeisenbergEditorUiTests)
