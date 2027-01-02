cmake_minimum_required(VERSION 3.16)
project(solis VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Output directories matching PluginManager default search paths
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

if(DEFINED ENV{MINOR_ROOT_PATH} AND NOT "$ENV{MINOR_ROOT_PATH}" STREQUAL "")
    set(HOST_ROOT "$ENV{MINOR_ROOT_PATH}")
    # Writes a message-v1 event to build/CMakeFiles/CMakeConfigureLog.yaml
    message(STATUS "Detected HOST_ROOT path: ${HOST_ROOT}")
else()
    set(HOST_ROOT "/usr" "/usr/local")
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR SOLIS_DEBUG)
    message(STATUS "Detected SOLIS_DEBUG_BUILD on: ${SOLIS_DEBUG}")
    add_compile_definitions(SOLIS_DEBUG_BUILD)
endif()

# Build options for stress testing and runtime sanitizers
option(STRESS_TEST "Build end-to-end multi-branch stress test" OFF)
option(SOLIS_ENABLE_TSAN "Enable ThreadSanitizer (-fsanitize=thread)" OFF)
option(SOLIS_ENABLE_ASAN "Enable AddressSanitizer + UBSan (-fsanitize=address,undefined)" OFF)
option(UNIT_TEST "Build unit & integration test suite (app-test)" OFF)

if(SOLIS_ENABLE_TSAN AND SOLIS_ENABLE_ASAN)
    message(FATAL_ERROR "Cannot enable both TSan and ASan at the same time.")
endif()

if(SOLIS_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g -O1 -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

if(SOLIS_ENABLE_ASAN)
    add_compile_options(-fsanitize=address,undefined -g -O1 -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

find_package(Threads REQUIRED)

# Core library: libsolis
file(GLOB SOLIS_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/core/*.cpp"
)

add_library(solis SHARED ${SOLIS_CORE_SOURCES})

target_include_directories(solis
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/core>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/data-types>
        ${HOST_ROOT}/include
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(solis
    PUBLIC
        Threads::Threads
    PRIVATE
        ${CMAKE_DL_LIBS}
)

target_compile_options(solis PRIVATE -Wall -Wextra -Wpedantic)

# Helper function for building SOLIS plugins into build/plugins/
set_property(GLOBAL PROPERTY SOLIS_PLUGIN_TARGETS "")

function(solis_add_plugin target_name)
    add_library(${target_name} MODULE ${ARGN})
    target_link_libraries(${target_name} PRIVATE solis)
    set_target_properties(${target_name} PROPERTIES
        PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins
    )
    # Register every plugin target globally so codegen depends on all of them
    set_property(GLOBAL APPEND PROPERTY SOLIS_PLUGIN_TARGETS ${target_name})
endfunction()

# Subdirectories (enabled automatically once created)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/CMakeLists.txt)
    add_subdirectory(plugins)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt)
    add_subdirectory(tools)
endif()

# 2. Define an INTERFACE library representing the generated header
set(SOLIS_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated")
set(SOLIS_GENERATED_HEADER "${SOLIS_GENERATED_DIR}/elements_interface.hpp")
get_property(ALL_SOLIS_PLUGINS GLOBAL PROPERTY SOLIS_PLUGIN_TARGETS)

add_custom_command(
    OUTPUT "${SOLIS_GENERATED_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SOLIS_GENERATED_DIR}"
    COMMAND "${CMAKE_BINARY_DIR}/tools/solis-generate"
            -d "${CMAKE_BINARY_DIR}/plugins"
            --codegen -o "${SOLIS_GENERATED_HEADER}"
    DEPENDS solis-generate ${ALL_SOLIS_PLUGINS}
    COMMENT "Auto-generating typed C++ wrappers -> ${SOLIS_GENERATED_HEADER}"
    VERBATIM
)

add_custom_target(solis_codegen DEPENDS "${SOLIS_GENERATED_HEADER}")

add_library(solis_generated INTERFACE)
target_include_directories(solis_generated INTERFACE "${SOLIS_GENERATED_DIR}")
add_dependencies(solis_generated solis_codegen)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt)
    # enable_testing()
    add_subdirectory(examples)
endif()

# Conditionally include the stress test suite after the core library target is defined
if(STRESS_TEST)
    message(STATUS "Building SOLIS stress test suite")
    add_subdirectory(tests/leaking)
endif()

if(UNIT_TEST)
    enable_testing()
    find_package(GTest REQUIRED PATHS "${HOST_ROOT}" NO_DEFAULT_PATH)
    add_subdirectory(tests/unit)
endif()
