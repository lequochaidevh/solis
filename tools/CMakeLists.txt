file(GLOB TOOL_DIRS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(tool_name ${TOOL_DIRS})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}")
        file(GLOB TOOL_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${tool_name}/*.cpp"
        )
        if(TOOL_SOURCES)
            add_executable(${tool_name} ${TOOL_SOURCES})
            target_link_libraries(${tool_name} PRIVATE solis)
        endif()
    endif()
endforeach()
