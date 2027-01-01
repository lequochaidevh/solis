file(GLOB EXAMPLE_DIR RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(example_name ${EXAMPLE_DIR})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${example_name}")
        file(GLOB EXAMPLE_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${example_name}/*.cpp"
        )
        if(EXAMPLE_SOURCES)
            add_executable(${example_name} ${EXAMPLE_SOURCES})
            target_link_libraries(${example_name} PRIVATE solis solis_generated)

            set_target_properties(${example_name} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples"
            )

            install(TARGETS ${example_name} RUNTIME DESTINATION examples)
        endif()
    endif()
endforeach()

set(ASSET_SRC_DIR ${CMAKE_SOURCE_DIR}/examples/asset)
set(ASSET_DST_DIR ${CMAKE_BINARY_DIR}/examples)

file(GLOB ASSET_FILES CONFIGURE_DEPENDS "${ASSET_SRC_DIR}/*")

set(SYMLINK_COMMANDS COMMAND ${CMAKE_COMMAND} -E make_directory ${ASSET_DST_DIR})

foreach(SRC_FILE ${ASSET_FILES})
    if(NOT IS_DIRECTORY ${SRC_FILE})
        get_filename_component(FILE_NAME ${SRC_FILE} NAME)
        list(APPEND SYMLINK_COMMANDS
            COMMAND ${CMAKE_COMMAND} -E create_symlink ${SRC_FILE} ${ASSET_DST_DIR}/${FILE_NAME}
        )
    endif()
endforeach()

add_custom_target(link_all_assets ALL
    ${SYMLINK_COMMANDS}
    COMMENT "Creating symlinks for all files in examples/asset/ to build/examples/"
)
