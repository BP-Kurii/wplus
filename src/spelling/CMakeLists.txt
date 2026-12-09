# wplus_spelling: spell checking in a library of its own: the Hunspell reader, which
# words of a line are checked, and the checker with its worker. The window loads it with QLibrary
# after the start (wplus_create_spell_service), so it costs nothing while w+ starts; the editor
# only knows the SpellService interface. Tests link it directly.
add_library(wplus_spelling SHARED
    SpellChecker.cpp SpellChecker.h
    SpellDictionary.cpp SpellDictionary.h
    SpellText.cpp SpellText.h
)
generate_export_header(wplus_spelling BASE_NAME wplus_spelling
    EXPORT_FILE_NAME "${WPLUS_GENERATED_INCLUDE_DIR}/spelling/wplus_spelling_export.h")
set_target_properties(wplus_spelling PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "$ORIGIN")
target_link_libraries(wplus_spelling PUBLIC wplus_editor wplus_core Qt6::Core)

install(TARGETS wplus_spelling
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Runtime NAMELINK_SKIP)
