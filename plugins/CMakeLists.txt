file(GLOB_RECURSE SOLIS_PLUGIN_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*/*.cpp"
)

foreach(plugin_src ${SOLIS_PLUGIN_SOURCES})
    get_filename_component(plugin_name ${plugin_src} NAME_WE)
    solis_add_plugin(${plugin_name} ${plugin_src})
endforeach()