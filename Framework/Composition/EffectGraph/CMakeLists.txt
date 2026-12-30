add_library(HeisenbergEffectGraph STATIC
    EffectGraph.cpp
    EffectManifest.cpp
)
target_link_libraries(HeisenbergEffectGraph PUBLIC HeisenbergImageOperatorSystem PRIVATE nlohmann_json)
if(MSVC)
    target_compile_options(HeisenbergEffectGraph PRIVATE /utf-8)
endif()
