add_library(HeisenbergEditorUi STATIC
    Backend/EditorSession.cpp
    Backend/EditorSession.hpp
    Backend/MediaInfoProbe.cpp
    Backend/MediaInfoProbe.hpp
    Backend/PlayerController.cpp
    Backend/PlayerController.hpp
    Backend/QtExportController.cpp
    Backend/QtExportController.hpp
    MainWidget/ClipAppearanceDialog.cpp
    MainWidget/ClipAppearanceDialog.hpp
    MainWidget/ClipPropertiesPanel.cpp
    MainWidget/ClipPropertiesPanel.hpp
    MainWidget/ColorGradeDialog.cpp
    MainWidget/ColorGradeDialog.hpp
    MainWidget/ColorGradePanel.cpp
    MainWidget/ColorGradePanel.hpp
    MainWidget/MainWindow.cpp
    MainWidget/MainWindow.hpp
    MainWidget/MediaInfoPanel.cpp
    MainWidget/MediaInfoPanel.hpp
    MainWidget/MediaPoolWidget.cpp
    MainWidget/MediaPoolWidget.hpp
    MainWidget/RoundedPanel.cpp
    MainWidget/RoundedPanel.hpp
    MainWidget/TimelineWidget.cpp
    MainWidget/TimelineWidget.hpp
    MainWidget/VideoWidget.cpp
    MainWidget/VideoWidget.hpp
    MainWidget/EditorIcons.hpp
)
set_target_properties(HeisenbergEditorUi PROPERTIES AUTOMOC ON)
target_include_directories(HeisenbergEditorUi
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE Backend MainWidget
)
target_link_libraries(HeisenbergEditorUi
    PUBLIC HeisenbergFramework Qt6::Core Qt6::Gui Qt6::Widgets
    PRIVATE HeisenbergUtiles spdlog ffmpeg Qt6::Concurrent
)

add_executable(MainApp main.cpp)
target_link_libraries(MainApp PRIVATE HeisenbergEditorUi HeisenbergGpuRuntime HeisenbergUtiles)

foreach(target HeisenbergEditorUi MainApp)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
endforeach()

if(WIN32)
    if(NOT TARGET Qt6::windeployqt)
        message(FATAL_ERROR "The selected Qt installation must provide windeployqt to deploy MainApp.")
    endif()
    heisenberg_deploy_runtime(MainApp)
    add_custom_command(TARGET MainApp POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/Dependence/FFmpeg/windows/bin/ffmpeg.exe"
            "$<TARGET_FILE:Qt6::Concurrent>"
            "$<TARGET_FILE_DIR:MainApp>"
        COMMAND "$<TARGET_FILE:Qt6::windeployqt>"
            "$<TARGET_FILE:MainApp>" --no-translations
        COMMENT "Deploying Qt6 DLLs..."
        VERBATIM
    )
endif()
