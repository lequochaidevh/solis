file(GLOB TOOL_DIRS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/*")
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# use libpthread and define global symbol for dlopen() plugins
add_link_options(-pthread -Wl,--no-as-needed -Wl,--export-dynamic)

foreach(tool_name ${TOOL_DIRS})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}")
        # If the tool has a <tool_name>.cmake, include it directly (avoids sub-build dir collision)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}/${tool_name}.cmake")
            include("${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}/${tool_name}.cmake")
            continue()
        endif()

        file(GLOB TOOL_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}/*.cpp"
        )
        if(TOOL_SOURCES)
            add_executable(${tool_name} ${TOOL_SOURCES})
            target_link_libraries(${tool_name} PRIVATE solis Threads::Threads)
            set_target_properties(${tool_name} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools"
            )

            install(TARGETS ${tool_name} RUNTIME DESTINATION tools)
        endif()
    endif()
endforeach()
