# wplus_embed: the editor widget behind a C interface, e.g. for the
# C# UserControl in bindings/csharp. Installed as WPlus::embed.
add_library(wplus_embed SHARED
    wplus/wplus_embed.h
    wplus_embed.cpp
)
add_library(WPlus::embed ALIAS wplus_embed)
target_compile_definitions(wplus_embed PRIVATE WPLUS_EMBED_BUILD) # the version: wplus_version.h
set_target_properties(wplus_embed PROPERTIES
    EXPORT_NAME embed
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "$ORIGIN")
target_include_directories(wplus_embed PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/wplus>")
target_link_libraries(wplus_embed PRIVATE wplus_editor)

# For programs that embed the editor (C#), not for w+ itself: Development.
install(TARGETS wplus_embed EXPORT WPlusTargets
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Development
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development)
install(FILES wplus/wplus_embed.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/wplus/wplus" COMPONENT Development)
