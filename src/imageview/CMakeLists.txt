# wplus_imageview: the graphic view with LoupeMediaBox, in a library of its own. The
# window loads it with QLibrary when it first shows a picture (wplus_image_service), so neither it
# nor LoupeMediaBox is loaded while w+ starts. Built only when LoupeMediaBox is there
# (cmake/LoupeMediaBox.cmake); the window then simply has no graphic view.
if(NOT WPLUS_HAS_LOUPEMEDIABOX)
    return()
endif()

add_library(wplus_imageview SHARED
    ImageService.h
    ImageViewLibrary.cpp
)
generate_export_header(wplus_imageview BASE_NAME wplus_imageview
    EXPORT_FILE_NAME "${WPLUS_GENERATED_INCLUDE_DIR}/imageview/wplus_imageview_export.h")
set_target_properties(wplus_imageview PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "$ORIGIN")
target_include_directories(wplus_imageview PRIVATE "${PROJECT_SOURCE_DIR}/src" "${WPLUS_GENERATED_INCLUDE_DIR}")
target_link_libraries(wplus_imageview PRIVATE wplus_core lmb_qt6 lmb_core Qt6::Widgets)
if(TARGET wplus_not_running)
    add_dependencies(wplus_imageview wplus_not_running)
endif()

install(TARGETS wplus_imageview
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Runtime NAMELINK_SKIP)
