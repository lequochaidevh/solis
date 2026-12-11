file(GLOB TOOL_DIRS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(tool_name ${TOOL_DIRS})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}")
        file(GLOB TOOL_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}/*.cpp"
        )
        if(TOOL_SOURCES)
            add_executable(${tool_name} ${TOOL_SOURCES})
            target_link_libraries(${tool_name} PRIVATE solis)
            set_target_properties(${tool_name} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools"
            )

            install(TARGETS ${tool_name} RUNTIME DESTINATION tools)
        endif()
    endif()
endforeach()
