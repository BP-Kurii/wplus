# wplus_editor: the editor widget (EditorView with minimap and display filters).
# A shared library of its own; installed as WPlus::editor.
add_library(wplus_editor SHARED
    CompletionPopup.cpp CompletionPopup.h
    DisplayFilterSet.cpp DisplayFilterSet.h
    DocumentStructure.cpp DocumentStructure.h
    JsonSchema.cpp JsonSchema.h
    KeySort.cpp KeySort.h
    StructureChildren.h
    StructureQuery.cpp StructureQuery.h
    BinaryQuery.cpp BinaryQuery.h
    StructureValues.cpp StructureValues.h
    XmlSchema.cpp XmlSchema.h
    EditorSettings.h
    EditorTheme.cpp EditorTheme.h
    EditorView.cpp EditorView.h
    ColorPicker.cpp ColorPicker.h
    CsvSort.cpp CsvSort.h
    EditorViewCursors.cpp
    OccurrenceCounter.cpp OccurrenceCounter.h
    TextCommands.cpp TextCommands.h
    TypingBehavior.cpp TypingBehavior.h
    SpellService.cpp SpellService.h
    DiffDecorations.cpp DiffDecorations.h
    FoldingModel.cpp FoldingModel.h
    BinaryAnalysis.cpp BinaryAnalysis.h
    FormatRegistry.cpp FormatRegistry.h
    HexView.cpp HexView.h
    EntropyBar.cpp EntropyBar.h
    ImageCache.cpp ImageCache.h
    InlineSuggestionProviders.cpp InlineSuggestionProviders.h
    MinimapView.cpp MinimapView.h
    NotesColumn.cpp NotesColumn.h
)
add_library(WPlus::editor ALIAS wplus_editor)
generate_export_header(wplus_editor BASE_NAME wplus_editor
    EXPORT_FILE_NAME "${WPLUS_GENERATED_INCLUDE_DIR}/editor/wplus_editor_export.h")
set_target_properties(wplus_editor PROPERTIES
    EXPORT_NAME editor
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "$ORIGIN")
target_link_libraries(wplus_editor PUBLIC wplus_core wplus_pluginapi Qt6::Gui Qt6::Widgets)

install(TARGETS wplus_editor EXPORT WPlusTargets
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Runtime NAMELINK_COMPONENT Development
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development)
file(GLOB WPLUS_EDITOR_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
install(FILES ${WPLUS_EDITOR_HEADERS} "${WPLUS_GENERATED_INCLUDE_DIR}/editor/wplus_editor_export.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/wplus/editor" COMPONENT Development)
