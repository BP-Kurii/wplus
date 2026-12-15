# wplus_add_test(<name> [GUI] [APP]): one Qt Test executable per area.
# GUI tests link the editor widget and run on the "offscreen" platform;
# APP tests also link the application code (window, settings, dialogs).
function(wplus_add_test name)
    cmake_parse_arguments(ARG "GUI;APP" "" "" ${ARGN})
    if(ARG_APP)
        set(ARG_GUI ON)
    endif()
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE wplus_core Qt6::Test)
    target_link_libraries(${name} PRIVATE wplus_builtin_plugins) # the plugin classes, linked directly
    add_test(NAME ${name} COMMAND ${name})
    # The dictionaries next to the program are not the tests' (also set in TestUtil.h).
    # No installed unpacking program either (WinRAR.exe must never start from a test).
    set(environment "WPLUS_DICTIONARY_DIR=set:none" "WPLUS_SCHEMA_DIR=set:none" "WPLUS_NO_NETWORK=set:1"
        "WPLUS_ARCHIVE_TOOLS=set:none")
    if(ARG_GUI)
        target_link_libraries(${name} PRIVATE wplus_editor)
        if(ARG_APP)
            target_link_libraries(${name} PRIVATE wplus_app)
            add_dependencies(${name} wplus_bundled_plugins) # the main window loads them
        endif()
        list(APPEND environment "QT_QPA_PLATFORM=set:offscreen")
        if(WIN32)
            # The offscreen platform has no font database of its own on Windows.
            list(APPEND environment "QT_QPA_FONTDIR=set:$ENV{SystemRoot}/Fonts")
        endif()
    endif()
    if(WIN32)
        # windeployqt copies only the windows platform plugin into the build
        # directory; GUI tests need "offscreen" from the Qt installation.
        list(APPEND environment
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            "QT_PLUGIN_PATH=set:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")
    endif()
    if(environment)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${environment}")
    endif()
endfunction()

# Sample files in assets-test/samples (kept in the project) and the generated large
# files in assets-test/large (tst_assets_large skips them if they do not exist).
wplus_add_test(tst_appsettings APP)
wplus_add_test(tst_assets APP)
wplus_add_test(tst_assets_large APP)
wplus_add_test(tst_autoformat APP)
wplus_add_test(tst_autosign APP)
wplus_add_test(tst_binaryformats APP)
wplus_add_test(tst_bytes)
wplus_add_test(tst_binarytemplate)
wplus_add_test(tst_byteops GUI)
foreach(test tst_assets tst_assets_large tst_binaryformats tst_bytes tst_binarytemplate tst_byteops)
    target_compile_definitions(${test} PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
endforeach()
set_tests_properties(tst_assets_large PROPERTIES TIMEOUT 3600 LABELS slow)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    # cmake --build --preset windows --target generate_test_assets
    add_custom_target(generate_test_assets
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/testassets/generate_test_assets.py" --large
        COMMENT "Generating the test files in assets-test (5 GB log, 2 GB JSON, ...)"
        USES_TERMINAL)
endif()
wplus_add_test(tst_changetracker)
wplus_add_test(tst_completion APP)
wplus_add_test(tst_document)
wplus_add_test(tst_indentation)
wplus_add_test(tst_version)
target_compile_definitions(tst_version PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_editorview GUI)
wplus_add_test(tst_embed GUI)
target_link_libraries(tst_embed PRIVATE wplus_embed)
target_compile_definitions(tst_embed PRIVATE WPLUS_TEST_VERSION="${PROJECT_VERSION}")
wplus_add_test(tst_encoding)
wplus_add_test(tst_yara)
wplus_add_test(tst_disassembler)
wplus_add_test(tst_macros)
wplus_add_test(tst_imagetools)
wplus_add_test(tst_graphicview APP)
wplus_add_test(tst_macrowindow APP)
target_compile_definitions(tst_macrowindow PRIVATE WPLUS_TEST_CMAKE="${CMAKE_COMMAND}")
target_compile_definitions(tst_disassembler PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_yara PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_external APP)
wplus_add_test(tst_finddialog APP)
wplus_add_test(tst_folding APP)
wplus_add_test(tst_ini APP)
wplus_add_test(tst_toml)
wplus_add_test(tst_inline APP)
wplus_add_test(tst_json APP)
wplus_add_test(tst_structurequery GUI)
wplus_add_test(tst_keysort APP)
wplus_add_test(tst_logscan)
wplus_add_test(tst_logfilter GUI APP)
wplus_add_test(tst_texttools GUI APP)
wplus_add_test(tst_colors GUI APP)
wplus_add_test(tst_csv GUI APP)
wplus_add_test(tst_htmlexport GUI APP)
wplus_add_test(tst_dataconvert APP)
wplus_add_test(tst_jsonschema GUI)
wplus_add_test(tst_httpheaders APP)
wplus_add_test(tst_linedecoder)
wplus_add_test(tst_lineindex)
wplus_add_test(tst_mainwindow APP)
wplus_add_test(tst_markdown APP)
wplus_add_test(tst_markdown_commands APP)
wplus_add_test(tst_markdown_table APP)
wplus_add_test(tst_markdown_render APP)
wplus_add_test(tst_piecetable)
wplus_add_test(tst_preferences APP)
wplus_add_test(tst_progress APP)
wplus_add_test(tst_readonly APP)

# An external plugin (separate .dll/.so) that tst_plugins loads with QPluginLoader.
# It lives in its own sub-directory together with a library it depends on
# (like a gzip plugin with zlib): test_plugins/<config>/sample/.
set(WPLUS_SAMPLE_DIR "${CMAKE_BINARY_DIR}/test_plugins/$<CONFIG>/sample")
add_library(wplus_sample_helper SHARED plugins/SampleHelper.cpp plugins/SampleHelper.h)
target_compile_definitions(wplus_sample_helper PRIVATE WPLUS_SAMPLE_HELPER_BUILD)
set_target_properties(wplus_sample_helper PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${WPLUS_SAMPLE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${WPLUS_SAMPLE_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test_plugins_lib/$<CONFIG>")
add_library(wplus_sample_plugin MODULE plugins/SamplePlugin.cpp)
target_link_libraries(wplus_sample_plugin PRIVATE wplus_pluginapi wplus_sample_helper)
set_target_properties(wplus_sample_plugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${WPLUS_SAMPLE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${WPLUS_SAMPLE_DIR}"
    # Linux: find the helper only next to the plugin. A normal build RPATH would also hold the
    # helper's absolute build folder, so a copy without its helper still loaded (tst_plugins).
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "$ORIGIN")
# Its own German translation in its resources, as an external plugin would ship it.
qt_add_lrelease(wplus_sample_plugin
    TS_FILES plugins/translations/org.wplus.test.sample_de.ts plugins/translations/org.wplus.test.sample_en.ts
    QM_FILES_OUTPUT_VARIABLE WPLUS_SAMPLE_QM)
qt_add_resources(wplus_sample_plugin "sample_translations" PREFIX "/i18n" BASE "${CMAKE_CURRENT_BINARY_DIR}"
    FILES ${WPLUS_SAMPLE_QM})
# A plugin built against a frozen copy of plugin API 1.21, never the current header:
# tst_plugins checks that w+ still loads and runs it.
add_library(wplus_compat_plugin MODULE plugins/compat/CompatPlugin.cpp)
target_include_directories(wplus_compat_plugin PRIVATE plugins/compat/api-1.21)
target_link_libraries(wplus_compat_plugin PRIVATE Qt6::Widgets)
set_target_properties(wplus_compat_plugin PROPERTIES
    AUTOMOC ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test_plugins/$<CONFIG>/compat"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test_plugins/$<CONFIG>/compat")
# A language pack: descriptions in its resources and a language made by the engine,
# in a directory of its own (the other plugin tests count the plugins of test_plugins).
add_library(wplus_languagepack_plugin MODULE plugins/languagepack/LanguagePackPlugin.cpp)
target_link_libraries(wplus_languagepack_plugin PRIVATE wplus_pluginapi)
set_target_properties(wplus_languagepack_plugin PROPERTIES
    AUTOMOC ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test_language_packs/$<CONFIG>"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test_language_packs/$<CONFIG>")
qt_add_resources(wplus_languagepack_plugin "languagepack" PREFIX "/test-language-pack"
    BASE plugins/languagepack
    FILES plugins/languagepack/languages/toy.json plugins/languagepack/languages/commands/toy.json
          plugins/languagepack/toyplus.json)
wplus_add_test(tst_languagepacks APP)
add_dependencies(tst_languagepacks wplus_languagepack_plugin)
target_compile_definitions(tst_languagepacks PRIVATE
    WPLUS_LANGUAGE_PACK_DIR="${CMAKE_BINARY_DIR}/test_language_packs/$<CONFIG>")
wplus_add_test(tst_plugins APP)
wplus_add_test(tst_pluginsettings APP)
wplus_add_test(tst_ghostplugins APP)
add_dependencies(tst_plugins wplus_sample_plugin wplus_compat_plugin)
target_compile_definitions(tst_plugins PRIVATE
    WPLUS_SAMPLE_PLUGIN_DIR="${CMAKE_BINARY_DIR}/test_plugins/$<CONFIG>")
wplus_add_test(tst_search)
wplus_add_test(tst_searchedits APP)
wplus_add_test(tst_session APP)
wplus_add_test(tst_translations APP)
wplus_add_test(tst_unicode APP)
wplus_add_test(tst_hexview APP)
wplus_add_test(tst_fileassociations APP)
wplus_add_test(tst_print APP)
wplus_add_test(tst_shortcuts APP)
wplus_add_test(tst_contextmenu APP)
wplus_add_test(tst_websource APP)
wplus_add_test(tst_readingview APP)
target_compile_definitions(tst_readingview PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_commandpalette APP)
wplus_add_test(tst_jumphistory APP)
wplus_add_test(tst_outline APP)
wplus_add_test(tst_singleinstance APP)
wplus_add_test(tst_portable APP)
wplus_add_test(tst_cli)
target_link_libraries(tst_cli PRIVATE wplus_cli)
target_compile_definitions(tst_cli PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_remotecontrol APP)
wplus_add_test(tst_bundledlibrary APP)
wplus_add_test(tst_settingsprofiles APP)
wplus_add_test(tst_clitools APP)
wplus_add_test(tst_clisession GUI APP)
target_compile_definitions(tst_clitools PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_spliteditor APP)
wplus_add_test(tst_folderpanel APP)
wplus_add_test(tst_documenttypes APP)
wplus_add_test(tst_issuespanel APP)
wplus_add_test(tst_textcommands GUI)
wplus_add_test(tst_multicursor GUI)
wplus_add_test(tst_occurrences GUI)
wplus_add_test(tst_spelling)
wplus_add_test(tst_spelltext APP)
wplus_add_test(tst_spellchecker APP)
wplus_add_test(tst_themes APP)
target_link_libraries(tst_spellchecker PRIVATE wplus_spelling)
target_link_libraries(tst_spelling PRIVATE wplus_spelling)
target_link_libraries(tst_spelltext PRIVATE wplus_spelling)
target_compile_definitions(tst_spellchecker PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_spelling PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_print PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_hexview PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_archives APP)
target_compile_definitions(tst_archives PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
# Real installers (*.exe directly in assets-test, git-ignored, several GB): skipped without them.
wplus_add_test(tst_archives_real APP)
target_compile_definitions(tst_archives_real PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
set_tests_properties(tst_archives_real PROPERTIES TIMEOUT 3600 LABELS slow)
wplus_add_test(tst_documenttabs APP)
wplus_add_test(tst_textmarks)
wplus_add_test(tst_notes)
wplus_add_test(tst_textdiff)
wplus_add_test(tst_bytediff)
wplus_add_test(tst_foldercompare)
wplus_add_test(tst_foldercomparepanel APP)
wplus_add_test(tst_bookmarks APP)
wplus_add_test(tst_editingbasics APP)
wplus_add_test(tst_notesstore APP)
wplus_add_test(tst_markers APP)
wplus_add_test(tst_language APP)
wplus_add_test(tst_checksums APP)
target_compile_definitions(tst_checksums PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_panels APP)
wplus_add_test(tst_compare APP)
wplus_add_test(tst_api APP)
wplus_add_test(tst_curl APP)
wplus_add_test(tst_secrets APP)
wplus_add_test(tst_apivariables GUI APP)
wplus_add_test(tst_apiauth GUI APP)
wplus_add_test(tst_apibody GUI APP)
wplus_add_test(tst_apitls GUI APP)
wplus_add_test(tst_apicall GUI APP)
wplus_add_test(tst_apiextract GUI APP)
wplus_add_test(tst_apiimport GUI APP)
wplus_add_test(tst_reformat GUI APP)
target_compile_definitions(tst_reformat PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_languages GUI APP)
target_compile_definitions(tst_languages PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(tst_apiimport PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_apitls PRIVATE WPLUS_TEST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/tls")
target_link_libraries(tst_secrets PRIVATE monocypher) # known-answer vectors call Monocypher directly
wplus_add_test(tst_xml APP)
target_compile_definitions(tst_xml PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
wplus_add_test(tst_yaml APP)
target_compile_definitions(tst_yaml PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_unicode PRIVATE WPLUS_TEST_ASSETS_DIR="${PROJECT_SOURCE_DIR}/assets-test")
target_compile_definitions(tst_translations PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_largefile_benchmark)
set_tests_properties(tst_largefile_benchmark PROPERTIES LABELS slow)

# The C# UserControl (bindings/csharp) against the real native editor, on Windows
# when the .NET SDK is installed. The test's window stays hidden. It needs Qt's real
# Windows platform (it embeds into a native window), so an inherited
# QT_QPA_PLATFORM=offscreen is removed.
find_program(WPLUS_DOTNET dotnet)
if(WIN32 AND WPLUS_DOTNET)
    add_test(NAME csharp_usercontrol
        COMMAND "${WPLUS_DOTNET}" run -c $<CONFIG>
                --project "${PROJECT_SOURCE_DIR}/bindings/csharp/WPlus.Editor.Tests/WPlus.Editor.Tests.csproj")
    set_tests_properties(csharp_usercontrol PROPERTIES
        LABELS slow
        TIMEOUT 300
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:wplus_embed>;QT_PLUGIN_PATH=set:$<TARGET_FILE_DIR:Qt6::Core>/../plugins;QT_QPA_PLATFORM=unset:;DOTNET_CLI_TELEMETRY_OPTOUT=set:1;DOTNET_NOLOGO=set:1;WPLUS_EXPECTED_VERSION=set:${PROJECT_VERSION}")
endif()
wplus_add_test(tst_git APP)
wplus_add_test(tst_schemalibrary APP)
target_compile_definitions(tst_schemalibrary PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_demo APP)
target_compile_definitions(tst_demo PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
wplus_add_test(tst_xmlschema GUI)
target_compile_definitions(tst_xmlschema PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(tst_logscan PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(tst_colors PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(tst_csv PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(tst_htmlexport PRIVATE WPLUS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_subdirectory(fuzz)
# FTP against a server inside the test, SFTP against fake_sftp (asks through SSH_ASKPASS).
add_executable(fake_sftp fake_sftp.cpp)
target_link_libraries(fake_sftp PRIVATE Qt6::Core)
wplus_add_test(tst_remotefiles APP)
target_link_libraries(tst_remotefiles PRIVATE Qt6::Network)
target_compile_definitions(tst_remotefiles PRIVATE FAKE_SFTP_PATH="$<TARGET_FILE:fake_sftp>")
add_dependencies(tst_remotefiles fake_sftp)
