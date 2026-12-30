include(GoogleTest)
add_executable(HeisenbergImageOperatorSystemTests
    ImageOperatorSystemTests.cpp
    EffectGraphTests.cpp
)
target_link_libraries(HeisenbergImageOperatorSystemTests PRIVATE HeisenbergEffectGraph GTest::gtest_main)
gtest_discover_tests(HeisenbergImageOperatorSystemTests PROPERTIES TIMEOUT 15)
