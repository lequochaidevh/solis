file(GLOB EXAMPLE_DIR RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(example_name ${EXAMPLE_DIR})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${example_name}")
        file(GLOB EXAMPLE_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${example_name}/*.cpp"
        )
        if(EXAMPLE_SOURCES)
            add_executable(${example_name} ${EXAMPLE_SOURCES})
            target_link_libraries(${example_name} PRIVATE solis)

            set_target_properties(${example_name} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples"
            )

            install(TARGETS ${example_name} RUNTIME DESTINATION examples)
        endif()
    endif()
endforeach()
