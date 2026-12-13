cmake_minimum_required(VERSION 3.16)
project(solis VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Output directories matching PluginManager default search paths
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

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
function(solis_add_plugin target_name)
    add_library(${target_name} MODULE ${ARGN})
    target_link_libraries(${target_name} PRIVATE solis)
    set_target_properties(${target_name} PROPERTIES
        PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins
    )
endfunction()

# Subdirectories (enabled automatically once created)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/CMakeLists.txt)
    add_subdirectory(plugins)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt)
    add_subdirectory(tools)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt)
    # enable_testing()
    add_subdirectory(examples)
endif()
