# Header-only plugin API. External plugins only need this header and Qt.
# Installed as WPlus::pluginapi.
add_library(wplus_pluginapi INTERFACE)
add_library(WPlus::pluginapi ALIAS wplus_pluginapi)
set_target_properties(wplus_pluginapi PROPERTIES EXPORT_NAME pluginapi)
target_include_directories(wplus_pluginapi INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/wplus>")
target_link_libraries(wplus_pluginapi INTERFACE Qt6::Core Qt6::Widgets)

install(TARGETS wplus_pluginapi EXPORT WPlusTargets COMPONENT Development)
install(FILES wplus/PluginApi.h wplus/DataValue.h wplus/YamlValue.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/wplus/wplus"
    COMPONENT Development)
