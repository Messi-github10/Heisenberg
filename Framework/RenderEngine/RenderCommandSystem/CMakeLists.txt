add_library(HeisenbergCommandRecording STATIC
    CommandBuilder/CommandBuilder.cpp
    CommandBuilder/CommandValidator.cpp
    CommandList/CommandStorage.cpp
    CommandList/CommandList.cpp
)
target_link_libraries(HeisenbergCommandRecording PUBLIC HeisenbergRhiHandles)
if(HEISENBERG_IMAGE_OPERATORS_ONLY)
    return()
endif()

add_library(HeisenbergRenderCommandSystem STATIC
    CommandExecutor/CommandExecutor.cpp
)
target_link_libraries(HeisenbergRenderCommandSystem PUBLIC
    HeisenbergCommandRecording HeisenbergRenderHardwareInterface HeisenbergGpuLifetime
)
