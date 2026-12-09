cmake_minimum_required(VERSION 3.21)

# The speech plugin for w+: voice commands and dictation with whisper.cpp or Vosk,
# locally. Not part of w+: a project of its own, built against w+'s public plugin API only
# (wplus/PluginApi.h), with the same compiler, Qt version and configuration as w+.
project(wplus_speech VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

set(WPLUS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "The w+ sources (for wplus/PluginApi.h)")
set(WPLUS_SPEECH_CUDA "AUTO" CACHE STRING "CUDA backend: AUTO (when the CUDA toolkit is found), ON or OFF")
set(WPLUS_SPEECH_VULKAN "AUTO" CACHE STRING "Vulkan backend: AUTO (when the Vulkan SDK is found), ON or OFF")

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Test)

# Everything is built into <build>/bin/<config> (whisper.cpp puts its libraries there), so the
# test finds the backends next to it. The target speech_package then copies the plugin and its
# libraries to <build>/<config>/speech: copy that folder into w+'s "plugins" folder.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_subdirectory(third_party)

# The parts that need no microphone and no window (tested by tst_speech).
add_library(wplus_speech_core STATIC
    src/Segmenter.cpp src/Segmenter.h
    src/Dictation.cpp src/Dictation.h
    src/VoiceCommands.cpp src/VoiceCommands.h
    src/CustomCommands.cpp src/CustomCommands.h
    src/WhisperRecognizer.cpp src/WhisperRecognizer.h
    src/Recognizer.h
    src/Models.cpp src/Models.h
    src/WavFile.cpp src/WavFile.h)
target_include_directories(wplus_speech_core PUBLIC src)
target_link_libraries(wplus_speech_core PUBLIC Qt6::Core whisper ggml)
set_target_properties(wplus_speech_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(wplus_speech MODULE
    src/SpeechPlugin.cpp src/SpeechPlugin.h
    src/SpeechSession.cpp src/SpeechSession.h
    src/AudioCapture.cpp src/AudioCapture.h
    src/SpeechSettingsPage.cpp src/SpeechSettingsPage.h
    src/Icons.cpp src/Icons.h
    src/LevelMeter.cpp src/LevelMeter.h
    speech.json)
target_include_directories(wplus_speech PRIVATE "${WPLUS_SOURCE_DIR}/src/pluginapi")
target_link_libraries(wplus_speech PRIVATE wplus_speech_core Qt6::Widgets Qt6::Network)
if(UNIX)
    set_target_properties(wplus_speech PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    target_link_libraries(wplus_speech PRIVATE ${CMAKE_DL_LIBS} pthread m)
endif()

enable_testing()
add_executable(tst_speech tests/tst_speech.cpp)
target_link_libraries(tst_speech PRIVATE wplus_speech_core Qt6::Test)
target_compile_definitions(tst_speech PRIVATE SPEECH_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME tst_speech COMMAND tst_speech)

# The folder to install: the plugin, whisper, ggml and every backend library ggml loads.
get_property(ggml_targets DIRECTORY third_party/whisper.cpp/ggml/src PROPERTY BUILDSYSTEM_TARGETS)
add_custom_target(speech_package ALL
    COMMAND ${CMAKE_COMMAND} -DFROM=$<TARGET_FILE_DIR:wplus_speech> -DTO=${CMAKE_BINARY_DIR}/$<CONFIG>/speech
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyRuntime.cmake
    COMMENT "Speech plugin folder: ${CMAKE_BINARY_DIR}/<config>/speech")
add_dependencies(speech_package wplus_speech whisper ${ggml_targets})
if(TARGET parakeet)
    add_dependencies(speech_package parakeet) # built with whisper.cpp; keeps the folder the same every time
endif()

# For w+'s release scripts (create_release.bat/.sh): the component Runtime is the plugin's folder
# in the optional-plugins ZIP; whisper.cpp's own install rules (headers, CMake files) stay out.
install(DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>/speech/" DESTINATION speech COMPONENT Runtime USE_SOURCE_PERMISSIONS)
install(FILES README.md THIRD-PARTY-NOTICES.md DESTINATION speech COMPONENT Runtime)
install(FILES third_party/whisper.cpp/LICENSE DESTINATION speech/licenses RENAME whisper.cpp-LICENSE.txt COMPONENT Runtime)
install(FILES third_party/miniaudio/LICENSE DESTINATION speech/licenses RENAME miniaudio-LICENSE.txt COMPONENT Runtime)
