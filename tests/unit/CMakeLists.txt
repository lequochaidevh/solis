
file(GLOB UNIT_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
)

add_executable(app-test ${UNIT_TEST_SOURCES})

target_include_directories(app-test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

target_link_libraries(app-test PRIVATE
    solis
    solis_generated
    GTest::gtest
    GTest::gtest_main
    dl
    pthread
)

target_compile_definitions(app-test PRIVATE
    SOLIS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"
    SOLIS_TEST_LIB_PATH="$<TARGET_FILE:solis>"
)

include(GoogleTest)
gtest_discover_tests(app-test)
