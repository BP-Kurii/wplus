cmake_minimum_required(VERSION 3.25)
# The version is set here by hand for each release (major.minor.patch); the build number comes
# from build-number.txt, which create_release.bat/.sh raise by one for every release build.
project(wplus VERSION 1.1.0 LANGUAGES C CXX) # C: third_party/monocypher
if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW) # install destinations like "./plugins" are normalized (Windows layout)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The libFuzzer program (tests/fuzz, preset linux-fuzz: clang with -fsanitize=fuzzer-no-link,address,undefined).
option(WPLUS_BUILD_FUZZERS "Build the libFuzzer program wplus_fuzz" OFF)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network PrintSupport Test LinguistTools)
qt_standard_project_setup(I18N_SOURCE_LANGUAGE en I18N_TRANSLATED_LANGUAGES de es fr it pl ru ja zh_CN zh_TW da nl)
# w+ builds with Qt 6.8 and every newer 6.x: nothing Qt had deprecated up to 6.8 may be used
# (newer deprecations only warn, their replacements may not exist in 6.8 yet).
add_compile_definitions(QT_DISABLE_DEPRECATED_UP_TO=0x060800)

include(GNUInstallDirs)
include(GenerateExportHeader)
include(CMakePackageConfigHelpers)
# Windows: the program is portable, so wplus.exe and its DLLs sit at the top of the
# installed folder and of the ZIP, not in bin\. Linux keeps the usual layout.
if(WIN32)
    set(CMAKE_INSTALL_BINDIR ".")
endif()

# Executables and DLLs end up side by side (Windows finds a program's DLLs only
# there, before main() runs). Linux shared libraries go to lib/.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
# Generated export headers (core/wplus_core_export.h, editor/wplus_editor_export.h).
set(WPLUS_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/include")

# Version and build number for the program, its file properties and "About w+":
# one source, nothing to edit by hand per build. A changed build-number.txt reconfigures.
set(WPLUS_BUILD_NUMBER 0)
if(EXISTS "${PROJECT_SOURCE_DIR}/build-number.txt")
    file(STRINGS "${PROJECT_SOURCE_DIR}/build-number.txt" _build_number LIMIT_COUNT 1 REGEX "^[0-9]+")
    if(_build_number)
        set(WPLUS_BUILD_NUMBER "${_build_number}")
    endif()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/build-number.txt")
configure_file(cmake/wplus_version.h.in "${WPLUS_GENERATED_INCLUDE_DIR}/wplus_version.h" @ONLY)

if(MSVC)
    # C4251/C4275: members/bases of exported classes from the STL or Qt. All
    # parts are built with the same compiler and runtime, so this is safe.
    add_compile_options(/W4 /permissive- /utf-8 /wd4251 /wd4275)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Hardening: an unknown memory error ends the program instead of running foreign code. It fixes
# no bug and costs about 1-2 % speed. Windows: Control Flow Guard (indirect calls only to real
# functions) and CET shadow stacks; /GS, ASLR and DEP are MSVC's defaults. Elsewhere: stack
# canaries, stack clash checks, checked memcpy/sprintf (needs optimization, so not in Debug),
# CET on x86 and read-only relocations. Ubuntu's GCC already does most of it; this makes it
# independent of the compiler's defaults.
if(MSVC)
    add_compile_options(/guard:cf)
    add_link_options(/GUARD:CF)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_link_options(/CETCOMPAT)
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-fstack-protector-strong)
    if(NOT WPLUS_BUILD_FUZZERS) # ASan checks memcpy itself; fortify would hide what it finds
        add_compile_options("$<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_compile_options(-fstack-clash-protection)
        add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
        add_compile_options(-fcf-protection)
    endif()
endif()

enable_testing()

# Windows: no build while this configuration's wplus.exe runs (its files are locked; a half
# finished build left new plugins beside the old program, which then loaded none of them).
if(WIN32)
    find_program(WPLUS_POWERSHELL NAMES powershell pwsh)
    if(WPLUS_POWERSHELL)
        # The path as written, not $<TARGET_FILE:wplus>: that would make this target depend on
        # the program, which depends on wplus_core, which depends on this target.
        if(CMAKE_CONFIGURATION_TYPES)
            set(wplus_program "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/wplus.exe")
        else()
            set(wplus_program "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/wplus.exe")
        endif()
        add_custom_target(wplus_not_running
            COMMAND "${WPLUS_POWERSHELL}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/build/check_not_running.ps1"
                    -Path "${wplus_program}"
            COMMENT "Checking that w+ is not running"
            VERBATIM)
    endif()
endif()

add_subdirectory(third_party/monocypher)
add_subdirectory(src/core)
add_subdirectory(src/pluginapi)
add_subdirectory(src/editor)
add_subdirectory(src/spelling)
include(cmake/LoupeMediaBox.cmake) # the graphic view, optional
add_subdirectory(src/imageview)
add_subdirectory(src/plugins)
add_subdirectory(src/embed)
add_subdirectory(src/cli)
add_subdirectory(src/app)
add_subdirectory(tests)

# ---------------------------------------------------------------- CMake package
# Other projects use the libraries with:
#   find_package(WPlus REQUIRED)
#   target_link_libraries(myapp PRIVATE WPlus::editor)   # or WPlus::core, WPlus::pluginapi
set(WPLUS_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/WPlus")
install(EXPORT WPlusTargets NAMESPACE WPlus:: DESTINATION "${WPLUS_CMAKE_DIR}" FILE WPlusTargets.cmake
    COMPONENT Development)
configure_package_config_file(cmake/WPlusConfig.cmake.in "${CMAKE_BINARY_DIR}/WPlusConfig.cmake"
    INSTALL_DESTINATION "${WPLUS_CMAKE_DIR}")
write_basic_package_version_file("${CMAKE_BINARY_DIR}/WPlusConfigVersion.cmake" COMPATIBILITY SameMinorVersion)
install(FILES "${CMAKE_BINARY_DIR}/WPlusConfig.cmake" "${CMAKE_BINARY_DIR}/WPlusConfigVersion.cmake"
    DESTINATION "${WPLUS_CMAKE_DIR}" COMPONENT Development)

# ---------------------------------------------------------------- release package
# Install components: "Runtime" is the program as users get it, "Development" the headers,
# import libraries, the embedding DLL and the CMake package for other projects.
# The Visual C++ runtime DLLs go next to wplus.exe (app-local, allowed by Microsoft), so the
# ZIP needs no vc_redist and no administrator; the Universal CRT is part of Windows 10/11.
set(WPLUS_DOC_DESTINATION "$<IF:$<BOOL:${WIN32}>,${CMAKE_INSTALL_BINDIR},${CMAKE_INSTALL_DATADIR}/doc/wplus>")
install(FILES LICENSE NOTICE THIRD-PARTY-NOTICES.md CLI.md DESTINATION "${WPLUS_DOC_DESTINATION}" COMPONENT Runtime)
# The texts of the LGPL v3 (Qt, linked dynamically) and the GPL v3 it builds on.
install(FILES licenses/LGPL-3.0.txt licenses/GPL-3.0.txt DESTINATION "${WPLUS_DOC_DESTINATION}/licenses" COMPONENT Runtime)
if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT Runtime)
    set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
    include(InstallRequiredSystemLibraries)
endif()
# cpack -C Release: wplus-<version>-build<n>-<system>.zip with the Runtime component only.
set(CPACK_PACKAGE_NAME "wplus")
set(CPACK_PACKAGE_VENDOR "Patrick Baumgartner")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "w+ - a fast, clear editor for structured plain-text files")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
if(WIN32)
    set(_package_system "windows-x64")
else()
    set(_package_system "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
    string(TOLOWER "${_package_system}" _package_system)
endif()
set(CPACK_PACKAGE_FILE_NAME "wplus-${PROJECT_VERSION}-build${WPLUS_BUILD_NUMBER}-${_package_system}")
set(CPACK_GENERATOR ZIP)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_ALL Runtime)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE) # one archive, named CPACK_PACKAGE_FILE_NAME
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)             # everything in one folder inside the ZIP
set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)   # also with component archives
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/package")
include(CPack)
