cmake_minimum_required(VERSION 3.21)

# The assistant plugin for w+: chat with Claude, ChatGPT, Gemini, Ollama or an
# OpenAI-compatible server about the document. Not part of w+: a project of its own, built
# against w+'s public plugin API only (wplus/PluginApi.h, 1.44 or later: the secret store, proposals, documents),
# with the same compiler, Qt version and configuration as w+. No third-party code: Qt Network
# speaks to the providers.
project(wplus_assistant VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

set(WPLUS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "The w+ sources (for wplus/PluginApi.h)")

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Test LinguistTools)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# The parts without a window (tested by tst_assistant).
add_library(wplus_assistant_core STATIC
    src/Providers.cpp src/Providers.h
    src/ChatSession.cpp src/ChatSession.h
    src/ProjectContext.cpp src/ProjectContext.h
    src/Tools.cpp
    src/GitTools.cpp src/GitTools.h src/Tools.h
    src/McpServer.cpp src/McpServer.h
    src/CliTools.cpp src/CliTools.h
    src/SecretMask.h
    src/UserTools.cpp src/UserTools.h)
target_include_directories(wplus_assistant_core PUBLIC src "${WPLUS_SOURCE_DIR}/src/pluginapi")
target_link_libraries(wplus_assistant_core PUBLIC Qt6::Core Qt6::Network)
set_target_properties(wplus_assistant_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(wplus_assistant MODULE
    src/AssistantPlugin.cpp src/AssistantPlugin.h
    src/AssistantPanel.cpp src/AssistantPanel.h
    src/ChatView.cpp src/ChatView.h
    src/AssistantSettings.cpp src/AssistantSettings.h
    src/AssistantSettingsPage.cpp src/AssistantSettingsPage.h
    assistant.json)
target_include_directories(wplus_assistant PRIVATE "${WPLUS_SOURCE_DIR}/src/pluginapi")
target_link_libraries(wplus_assistant PRIVATE wplus_assistant_core Qt6::Widgets)
if(UNIX)
    set_target_properties(wplus_assistant PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endif()

# Translations: built into the plugin as :/i18n/org.wplus.assistant_<language>.qm.
# After changing texts: `cmake --build --preset windows --target update_translations`, then
# `python -I tools/translations_de.py` (tst_assistant fails while a text is untranslated).
# The English file only holds the plural forms of %n texts.
set(ASSISTANT_TS)
foreach(language de es fr it pl ru ja zh_CN zh_TW da nl) # the languages w+ ships
    list(APPEND ASSISTANT_TS translations/org.wplus.assistant_${language}.ts)
endforeach()
set(ASSISTANT_PLURALS_TS translations/org.wplus.assistant_en.ts)
qt_add_lupdate(TS_FILES ${ASSISTANT_TS} PLURALS_TS_FILE ${ASSISTANT_PLURALS_TS}
    SOURCE_TARGETS wplus_assistant wplus_assistant_core
    OPTIONS -no-obsolete -locations none)
qt_add_lrelease(TS_FILES ${ASSISTANT_TS} ${ASSISTANT_PLURALS_TS} QM_FILES_OUTPUT_VARIABLE ASSISTANT_QM)
qt_add_resources(wplus_assistant "assistant_translations" PREFIX "/i18n" BASE "${CMAKE_CURRENT_BINARY_DIR}"
    FILES ${ASSISTANT_QM})

# For w+'s release scripts (create_release.bat/.sh): the component Runtime is the plugin's folder
# in the optional-plugins ZIP.
install(TARGETS wplus_assistant LIBRARY DESTINATION assistant COMPONENT Runtime) # a MODULE is a LIBRARY everywhere
install(FILES README.md DESTINATION assistant COMPONENT Runtime)

enable_testing()
add_executable(fake_claude tests/fake_claude.cpp) # stands in for Claude Code
add_executable(tst_assistant tests/tst_assistant.cpp)
target_link_libraries(tst_assistant PRIVATE wplus_assistant_core Qt6::Test)
target_compile_definitions(tst_assistant PRIVATE FAKE_CLAUDE="$<TARGET_FILE:fake_claude>"
                                                ASSISTANT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(tst_assistant fake_claude)
add_test(NAME tst_assistant COMMAND tst_assistant)
add_executable(tst_chatview tests/tst_chatview.cpp src/ChatView.cpp src/ChatView.h)
target_link_libraries(tst_chatview PRIVATE wplus_assistant_core Qt6::Widgets Qt6::Test)
set_target_properties(tst_chatview PROPERTIES AUTOMOC ON)
add_test(NAME tst_chatview COMMAND tst_chatview)
set_tests_properties(tst_chatview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(tst_assistant PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
