# The graphic view uses LoupeMediaBox, the user's own media widget library. It is
# built here from its sources, with w+'s compiler and w+'s Qt: its C++ API and its Qt adapter
# only work in a process whose other parts were built the same way (a prebuilt MinGW DLL or one
# against the system Qt would not do). Without the sources w+ builds without the graphic view.
#
#   -DWPLUS_LOUPEMEDIABOX_DIR=<path to LoupeMediaBox>   (default: a LoupeMediaBox folder next to
#                                                         w+ or one level above; "none" turns it off)
set(_lmb_default "")
foreach(_candidate "${PROJECT_SOURCE_DIR}/../LoupeMediaBox" "${PROJECT_SOURCE_DIR}/../../LoupeMediaBox")
    if(NOT _lmb_default AND EXISTS "${_candidate}/core/include/lmb/loupe_media_box.h")
        get_filename_component(_lmb_default "${_candidate}" ABSOLUTE)
    endif()
endforeach()
set(WPLUS_LOUPEMEDIABOX_DIR "${_lmb_default}" CACHE PATH "LoupeMediaBox sources for the graphic view (empty or none: without)")

set(WPLUS_HAS_LOUPEMEDIABOX OFF)
if(WPLUS_LOUPEMEDIABOX_DIR AND NOT WPLUS_LOUPEMEDIABOX_DIR STREQUAL "none"
   AND EXISTS "${WPLUS_LOUPEMEDIABOX_DIR}/core/include/lmb/loupe_media_box.h")
    # Only the library and its Qt adapter: no tests, demos, Win32 adapter; its warnings are its own.
    set(BUILD_SHARED_LIBS ON)
    set(LMB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LMB_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
    set(LMB_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    set(LMB_BUILD_WIN32_ADAPTER OFF CACHE BOOL "" FORCE)
    set(LMB_BUILD_QT6_ADAPTER ON CACHE BOOL "" FORCE)
    add_subdirectory("${WPLUS_LOUPEMEDIABOX_DIR}" "${CMAKE_BINARY_DIR}/loupemediabox" EXCLUDE_FROM_ALL)
    unset(BUILD_SHARED_LIBS)
    if(TARGET lmb_core AND TARGET lmb_qt6)
        set(WPLUS_HAS_LOUPEMEDIABOX ON)
        # Beside w+'s own libraries: next to the program (Windows), in lib/ (Linux).
        foreach(_lmb_target lmb_core lmb_qt6)
            set_target_properties(${_lmb_target} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
                LIBRARY_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
                ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/loupemediabox/lib"
                INSTALL_RPATH "$ORIGIN")
            if(TARGET wplus_not_running)
                add_dependencies(${_lmb_target} wplus_not_running)
            endif()
        endforeach()
        # What users get: the two libraries, nothing else of LoupeMediaBox.
        install(TARGETS lmb_core lmb_qt6
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Runtime NAMELINK_SKIP)
        message(STATUS "w+: graphic view with LoupeMediaBox from ${WPLUS_LOUPEMEDIABOX_DIR}")
    endif()
endif()
if(NOT WPLUS_HAS_LOUPEMEDIABOX)
    message(STATUS "w+: no LoupeMediaBox (WPLUS_LOUPEMEDIABOX_DIR), built without the graphic view")
endif()
