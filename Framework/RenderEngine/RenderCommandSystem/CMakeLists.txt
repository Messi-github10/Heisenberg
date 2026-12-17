add_library(HeisenbergRenderCommandSystem STATIC
    CommandBuilder/CommandBuilder.cpp
    CommandBuilder/CommandValidator.cpp
    CommandList/CommandStorage.cpp
    CommandList/CommandList.cpp
    CommandExecutor/CommandExecutor.cpp
)
target_link_libraries(HeisenbergRenderCommandSystem PUBLIC
    HeisenbergRenderHardwareInterface HeisenbergGpuLifetime
)
