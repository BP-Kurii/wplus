# Application code as a library, so tests can use the window, settings and dialogs.
add_library(wplus_app STATIC
    AppSettings.cpp AppSettings.h
    FindDialog.cpp FindDialog.h
    MainWindow.cpp MainWindow.h
    PluginManager.cpp PluginManager.h
    ProgressCenter.cpp ProgressCenter.h
    ProgressIndicator.cpp ProgressIndicator.h
    PreferencesDialog.cpp PreferencesDialog.h
    PreferencesPages.cpp
    SearchController.cpp SearchController.h
    SearchResultsPanel.cpp SearchResultsPanel.h
    LogFilterPanel.cpp LogFilterPanel.h
    LogScanRunner.cpp LogScanRunner.h
    LogStatsPanel.cpp LogStatsPanel.h
    CsvTableView.cpp CsvTableView.h
    HtmlPage.cpp HtmlPage.h
    SessionStore.cpp SessionStore.h
    Translations.cpp Translations.h
    DataInspector.cpp DataInspector.h
    BinaryStructureModel.cpp BinaryStructureModel.h
    DocumentPage.cpp DocumentPage.h
    DocumentTabs.cpp DocumentTabs.h
    WindowsDialog.cpp WindowsDialog.h
    ThemedIcons.cpp ThemedIcons.h
    MarkActions.cpp MarkActions.h
    NotesStore.cpp NotesStore.h
    NoteActions.cpp NoteActions.h
    MarkerActions.cpp MarkerActions.h
    ShortcutMap.cpp ShortcutMap.h
    Themes.cpp Themes.h
    SystemColorScheme.cpp SystemColorScheme.h
    SpellDictionaries.cpp SpellDictionaries.h
    SchemaLibrary.cpp SchemaLibrary.h
    SpellDownloads.cpp SpellDownloads.h
    CharacterPanel.cpp CharacterPanel.h
    ClipboardHistory.cpp ClipboardHistory.h
    CommandPalette.cpp CommandPalette.h
    FolderComparePanel.cpp FolderComparePanel.h
    FolderPanel.cpp FolderPanel.h
    IssuesPanel.cpp IssuesPanel.h
    StringsPanel.cpp StringsPanel.h
    DisassemblyPanel.cpp DisassemblyPanel.h
    BundledLibrary.cpp BundledLibrary.h
    GraphicActions.cpp GraphicActions.h
    HelpWindow.cpp HelpWindow.h
    SettingsProfiles.cpp SettingsProfiles.h
    RemoteControlTools.cpp RemoteControlSession.cpp RemoteControlCall.h
    SettingsProfilesPage.cpp SettingsProfilesPage.h
    ImageAdjustDialog.cpp ImageAdjustDialog.h
    RemoteControl.cpp RemoteControl.h
    RemoteFiles.cpp RemoteFiles.h
    MacroController.cpp MacroController.h
    MacroDialogs.cpp MacroDialogs.h
    ValueSearchPanel.cpp ValueSearchPanel.h
    StructureDialog.cpp StructureDialog.h AppliedStructure.h
    PatchPanel.cpp PatchPanel.h
    JumpHistory.cpp JumpHistory.h
    OutlinePanel.cpp OutlinePanel.h
    PluginStructure.cpp PluginStructure.h
    ByteCompare.cpp ByteCompare.h
    BinaryTextDialog.cpp BinaryTextDialog.h
    ByteOperationsDialog.cpp ByteOperationsDialog.h
    CalculatorPanel.cpp CalculatorPanel.h
    HistogramPanel.cpp HistogramPanel.h
    YaraPanel.cpp YaraPanel.h
    ComparePage.cpp ComparePage.h
    CompareActions.cpp CompareActions.h
    Git.cpp Git.h
    GitActions.cpp GitActions.h
    Diagnostics.cpp Diagnostics.h
    ApiDefinitions.cpp ApiDefinitions.h
    ApiClient.cpp ApiClient.h
    ApiDialogs.cpp ApiDialogs.h
    ApiActions.cpp ApiActions.h
    ApiRunPanel.cpp ApiRunPanel.h
    ApiCurl.cpp ApiCurl.h
    SecretStore.cpp SecretStore.h
    ApiSecrets.cpp ApiSecrets.h
    ApiVariables.cpp ApiVariables.h
    ApiEnvironmentDialogs.cpp ApiEnvironmentDialogs.h
    ApiAuth.cpp ApiAuth.h
    ApiAuthEditor.cpp ApiAuthEditor.h
    ApiBodyEditor.cpp ApiBodyEditor.h
    ApiConnection.cpp ApiConnection.h
    ApiConnectionEditor.cpp ApiConnectionEditor.h
    ApiCall.cpp ApiCall.h
    ApiHistory.cpp ApiHistory.h
    ApiExtract.cpp ApiExtract.h
    ApiImport.cpp ApiImport.h
    ApiProjectImport.cpp ApiProjectImport.h
    DocumentPrinter.cpp DocumentPrinter.h PrintSettings.h
    FileAssociations.cpp FileAssociations.h
    FileAssociationsUi.cpp FileAssociationsUi.h
    UiColors.h
    FormatToolBar.cpp FormatToolBar.h FormatCommandDialog.cpp FormatCommandDialog.h
    GoToDialog.cpp GoToDialog.h
    ZoomControl.cpp ZoomControl.h
)
target_link_libraries(wplus_app PUBLIC wplus_editor wplus_cli Qt6::Network)
# Spell checking is loaded at run time: built with the app, never linked by it.
add_dependencies(wplus_app wplus_spelling)
if(TARGET wplus_imageview)
    add_dependencies(wplus_app wplus_imageview) # loaded at run time, built along
endif()
target_compile_definitions(wplus_app PRIVATE WPLUS_LIBDIR="${CMAKE_INSTALL_LIBDIR}")
target_link_libraries(wplus_app PRIVATE Qt6::PrintSupport) # File > Print and Print Preview # Network: the API menu
# Linux: the desktop portal's light/dark mode where Qt's platform theme does not know it
# (SystemColorScheme). Qt's xcb/wayland plugins load Qt DBus anyway.
if(UNIX AND NOT APPLE)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_link_libraries(wplus_app PRIVATE Qt6::DBus)
    target_compile_definitions(wplus_app PRIVATE WPLUS_HAVE_DBUS)
endif()
target_link_libraries(wplus_app PRIVATE monocypher) # the encrypted vault of API secrets
if(WIN32)
    target_link_libraries(wplus_app PRIVATE advapi32) # Windows Credential Manager
endif()

# Icon themes (built by tools/icons/build_icon_themes.py), available as :/icons/<theme>.
file(GLOB_RECURSE WPLUS_ICON_FILES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/icons/*")
qt_add_resources(wplus_app "icons" PREFIX "/" BASE "${PROJECT_SOURCE_DIR}/resources" FILES ${WPLUS_ICON_FILES})
# The program icon (resources/app, see its README): :/app/wplus-<size>.png for the windows,
# wplus.ico in the executable on Windows, hicolor icons on Linux.
file(GLOB WPLUS_APP_ICON_FILES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/app/wplus-*.png")
qt_add_resources(wplus_app "app_icon" PREFIX "/" BASE "${PROJECT_SOURCE_DIR}/resources" FILES ${WPLUS_APP_ICON_FILES})

# Translations (translations/wplus_<lang>.ts). Update them after changing UI texts with
#   cmake --build --preset windows --target update_translations
# The compiled .qm files are embedded as :/i18n/wplus_<lang>.qm.
# The plugins that come with w+ are libraries of their own; the program finds them
# in <program>/plugins, or on Linux after installation in <program>/<this path>.
file(RELATIVE_PATH _plugins_from_bin "/root/${CMAKE_INSTALL_BINDIR}" "/root/${WPLUS_PLUGIN_INSTALL_DIR}")
target_compile_definitions(wplus_app PRIVATE WPLUS_INSTALLED_PLUGIN_DIR="${_plugins_from_bin}")
# The dictionaries that come with w+ (resources/dictionaries): next to the program in the
# build folder and on Windows, under share/wplus on Linux (SpellDictionaries::bundledFolder).
if(WIN32)
    set(WPLUS_DICTIONARY_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/dictionaries")
else()
    set(WPLUS_DICTIONARY_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/wplus/dictionaries")
endif()
file(RELATIVE_PATH _dictionaries_from_bin "/root/${CMAKE_INSTALL_BINDIR}" "/root/${WPLUS_DICTIONARY_INSTALL_DIR}")
target_compile_definitions(wplus_app PRIVATE WPLUS_INSTALLED_DICTIONARY_DIR="${_dictionaries_from_bin}")
# The JSON Schemas that come with w+ (resources/schemas): the same places.
if(WIN32)
    set(WPLUS_SCHEMA_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/schemas")
else()
    set(WPLUS_SCHEMA_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/wplus/schemas")
endif()
file(RELATIVE_PATH _schemas_from_bin "/root/${CMAKE_INSTALL_BINDIR}" "/root/${WPLUS_SCHEMA_INSTALL_DIR}")
target_compile_definitions(wplus_app PRIVATE WPLUS_INSTALLED_SCHEMA_DIR="${_schemas_from_bin}")
# The user manual (manual/, Markdown with its pictures; Help > User Manual): the same places.
if(WIN32)
    set(WPLUS_MANUAL_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/manual")
else()
    set(WPLUS_MANUAL_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/wplus/manual")
endif()
file(RELATIVE_PATH _manual_from_bin "/root/${CMAKE_INSTALL_BINDIR}" "/root/${WPLUS_MANUAL_INSTALL_DIR}")
target_compile_definitions(wplus_app PRIVATE WPLUS_INSTALLED_MANUAL_DIR="${_manual_from_bin}")
get_property(_bundled_plugins GLOBAL PROPERTY WPLUS_BUNDLED_PLUGIN_TARGETS)

qt_add_translations(TARGETS wplus_app
    SOURCE_TARGETS wplus_core wplus_editor wplus_spelling ${_bundled_plugins} wplus_app
    TS_FILE_BASE wplus
    TS_FILE_DIR "${PROJECT_SOURCE_DIR}/translations")

qt_add_executable(wplus main.cpp)
if(WIN32)
    set(WPLUS_ICO "${PROJECT_SOURCE_DIR}/resources/app/wplus.ico")
    configure_file("${PROJECT_SOURCE_DIR}/resources/app/wplus.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/wplus.rc" @ONLY)
    target_sources(wplus PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/wplus.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/wplus.rc" PROPERTIES OBJECT_DEPENDS "${WPLUS_ICO}")
    # Qt's plugins and translations in one "qt" folder next to the program (user, 2026-11-15).
    qt_add_resources(wplus "qt_conf" PREFIX "/qt/etc" FILES qt.conf)
endif()
target_link_libraries(wplus PRIVATE wplus_app)
add_dependencies(wplus wplus_bundled_plugins)
if(TARGET wplus_console) # wplus.com belongs to the program: built with it (the release preset builds only "wplus")
    add_dependencies(wplus wplus_console)
endif()
add_custom_command(TARGET wplus POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/resources/dictionaries"
            "$<TARGET_FILE_DIR:wplus>/dictionaries"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/resources/schemas"
            "$<TARGET_FILE_DIR:wplus>/schemas"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/manual"
            "$<TARGET_FILE_DIR:wplus>/manual"
    VERBATIM)
# The version and build number come from the generated wplus_version.h.
set_target_properties(wplus PROPERTIES WIN32_EXECUTABLE ON)

if(WIN32)
    # Copy the Qt runtime next to the executable so it can be started directly.
    get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin "${_qmake}" DIRECTORY)
    # Plugins in qt\<type>, translations in qt\translations (German, English); no Direct3D
    # shader compiler (dxcompiler/dxil, only for Qt Quick), no touch or network-information plugins.
    set(WPLUS_DEPLOY_OPTIONS --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw
        --skip-plugin-types generic,networkinformation --translations de,en,es,fr,it,pl,ru,ja,zh_CN,zh_TW,da,nl)
    add_custom_command(TARGET wplus POST_BUILD
        COMMAND "${_qt_bin}/windeployqt.exe" --no-compiler-runtime ${WPLUS_DEPLOY_OPTIONS}
                --plugindir "$<TARGET_FILE_DIR:wplus>/qt" --translationdir "$<TARGET_FILE_DIR:wplus>/qt/translations"
                "$<TARGET_FILE:wplus>"
        VERBATIM)
endif()

# Installation: bin/ holds the program (and on Windows its DLLs);
# on Linux the libraries are in lib/ and found through the RPATH.
set_target_properties(wplus PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
install(TARGETS wplus RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/resources/dictionaries/" DESTINATION "${WPLUS_DICTIONARY_INSTALL_DIR}"
    COMPONENT Runtime)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/resources/schemas/" DESTINATION "${WPLUS_SCHEMA_INSTALL_DIR}"
    COMPONENT Runtime)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/manual/" DESTINATION "${WPLUS_MANUAL_INSTALL_DIR}"
    COMPONENT Runtime PATTERN "examples" EXCLUDE) # the screenshots' files stay in the source
# The translations as a starting point for the user's own: .ts without source paths,
# next to the program on Windows, under share/wplus on Linux.
if(WIN32)
    set(WPLUS_TRANSLATION_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/translations")
else()
    set(WPLUS_TRANSLATION_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/wplus/translations")
endif()
file(GLOB _wplus_ts CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/translations/wplus_*.ts")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/user-translations/stamp"
    COMMAND "${CMAKE_COMMAND}" -DIN=${PROJECT_SOURCE_DIR}/translations -DOUT=${CMAKE_CURRENT_BINARY_DIR}/user-translations
            -P "${PROJECT_SOURCE_DIR}/cmake/StripTsLocations.cmake"
    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/user-translations/stamp"
    DEPENDS ${_wplus_ts} "${PROJECT_SOURCE_DIR}/cmake/StripTsLocations.cmake" VERBATIM)
add_custom_target(wplus_user_translations ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/user-translations/stamp")
install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/user-translations/" DESTINATION "${WPLUS_TRANSLATION_INSTALL_DIR}"
    COMPONENT Runtime FILES_MATCHING PATTERN "wplus_*.ts")
install(FILES "${PROJECT_SOURCE_DIR}/resources/translations/README.md" DESTINATION "${WPLUS_TRANSLATION_INSTALL_DIR}"
    COMPONENT Runtime)
if(UNIX AND NOT APPLE)
    foreach(_icon IN LISTS WPLUS_APP_ICON_FILES)
        string(REGEX MATCH "wplus-([0-9]+)[.]png$" _match "${_icon}")
        install(FILES "${_icon}" DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${CMAKE_MATCH_1}x${CMAKE_MATCH_1}/apps" RENAME wplus.png
            COMPONENT Runtime)
    endforeach()
endif()
if(WIN32)
    # Copies the Qt runtime next to the installed program (windeployqt).
    # The same layout as the build folder: Qt's plugins and translations in bin/qt.
    string(REPLACE ";" " " _deploy_options "${WPLUS_DEPLOY_OPTIONS}")
    qt_generate_deploy_script(TARGET wplus OUTPUT_SCRIPT wplus_deploy_script CONTENT "
set(QT_DEPLOY_TRANSLATIONS_DIR \"${CMAKE_INSTALL_BINDIR}/qt/translations\")
qt_deploy_runtime_dependencies(
    EXECUTABLE \"${CMAKE_INSTALL_BINDIR}/$<TARGET_FILE_NAME:wplus>\"
    BIN_DIR \"${CMAKE_INSTALL_BINDIR}\"
    PLUGINS_DIR \"${CMAKE_INSTALL_BINDIR}/qt\"
    DEPLOY_TOOL_OPTIONS ${_deploy_options}
)")
    install(SCRIPT "${wplus_deploy_script}" COMPONENT Runtime)
endif()
