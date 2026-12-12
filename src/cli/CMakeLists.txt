# The command line and the one-w+-per-user channel it uses. QtCore and
# QtNetwork only: linked by the window (wplus_app) and by the console program wplus.com.
add_library(wplus_cli STATIC
    CliClient.cpp CliClient.h
    CliSpec.cpp CliSpec.h
    SingleInstance.cpp SingleInstance.h)
target_include_directories(wplus_cli PUBLIC "${PROJECT_SOURCE_DIR}/src" "${WPLUS_GENERATED_INCLUDE_DIR}")
target_link_libraries(wplus_cli PUBLIC Qt6::Core Qt6::Network)
if(WIN32)
    target_link_libraries(wplus_cli PRIVATE advapi32) # the user of the pipe's other end
endif()
set_target_properties(wplus_cli PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(WIN32)
    # wplus.com: the console half of wplus.exe (a windowed program's output never reaches a console).
    # Typed as "wplus" in a console, Windows takes the .com before the .exe (like devenv.com).
    add_executable(wplus_console ConsoleMain.cpp)
    target_link_libraries(wplus_console PRIVATE wplus_cli)
    set_target_properties(wplus_console PROPERTIES OUTPUT_NAME wplus SUFFIX ".com" PDB_NAME wplus_console)
    if(TARGET wplus_not_running)
        add_dependencies(wplus_console wplus_not_running)
    endif()
    install(TARGETS wplus_console RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime)
endif()
