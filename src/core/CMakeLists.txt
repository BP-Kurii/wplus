# wplus_core: document model, encodings and search. QtCore only, no GUI.
# A shared library of its own; installed as WPlus::core.
add_library(wplus_core SHARED
    ByteInspector.cpp ByteInspector.h
    BinaryTemplate.cpp BinaryTemplate.h
    template/Ast.h template/Lexer.cpp template/Lexer.h template/Parser.cpp template/Parser.h
    template/Interpreter.cpp template/Interpreter.h
    ExecutableMap.cpp ExecutableMap.h
    FtpReply.cpp FtpReply.h
    StackBudget.h
    BytePatches.cpp BytePatches.h
    ProgramSymbols.cpp ProgramSymbols.h
    StringScan.cpp StringScan.h
    Entropy.cpp Entropy.h
    ChangeTracker.cpp ChangeTracker.h
    Document.cpp Document.h
    Encoding.cpp Encoding.h
    FileSource.cpp FileSource.h
    Indentation.cpp Indentation.h
    ImageTools.cpp ImageTools.h
    TextPosition.cpp TextPosition.h
    LineDecoder.cpp LineDecoder.h
    NaturalCompare.cpp NaturalCompare.h
    LineIndex.cpp LineIndex.h
    LogScan.cpp LogScan.h
    LogStatistics.cpp LogStatistics.h
    PieceTable.cpp PieceTable.h
    SearchJob.cpp SearchJob.h
    SearchPattern.cpp SearchPattern.h
    TextSearch.cpp TextSearch.h
    TextMarks.cpp TextMarks.h
    Notes.cpp Notes.h
    FolderCompare.cpp FolderCompare.h
    TextDiff.cpp TextDiff.h
    ByteDiff.cpp ByteDiff.h
    ByteOps.cpp ByteOps.h
    BinaryText.cpp BinaryText.h
    Macro.cpp Macro.h
    NetworkPath.cpp NetworkPath.h
    ProjectRoot.cpp ProjectRoot.h
    SaveFile.cpp SaveFile.h
    Yara.cpp Yara.h
    X86Disassembler.cpp X86Disassembler.h
    Calculator.cpp Calculator.h
    ValueSearch.cpp ValueSearch.h
    Reformat.cpp Reformat.h ReformatC.cpp
    ValuePath.cpp ValuePath.h
    YamlReader.cpp YamlReader.h
    # Header-only YAML reader shared with the YAML plugin; listed for lupdate.
    ${PROJECT_SOURCE_DIR}/src/pluginapi/wplus/YamlValue.h ${PROJECT_SOURCE_DIR}/src/pluginapi/wplus/DataValue.h
)
if(TARGET wplus_not_running) # the first library: nothing is built while w+ runs
    add_dependencies(wplus_core wplus_not_running)
endif()
add_library(WPlus::core ALIAS wplus_core)
generate_export_header(wplus_core BASE_NAME wplus_core
    EXPORT_FILE_NAME "${WPLUS_GENERATED_INCLUDE_DIR}/core/wplus_core_export.h")
set_target_properties(wplus_core PROPERTIES
    EXPORT_NAME core
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden      # Linux exports only what Windows exports
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "$ORIGIN")
# The plugin API's QtCore-only headers (wplus/DataValue.h, wplus/YamlValue.h).
target_include_directories(wplus_core PRIVATE "${PROJECT_SOURCE_DIR}/src/pluginapi")
target_include_directories(wplus_core PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>"
    "$<BUILD_INTERFACE:${WPLUS_GENERATED_INCLUDE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/wplus>")
target_link_libraries(wplus_core PUBLIC Qt6::Core)

install(TARGETS wplus_core EXPORT WPlusTargets
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Runtime NAMELINK_COMPONENT Development
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development)
file(GLOB WPLUS_CORE_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
install(FILES ${WPLUS_CORE_HEADERS} "${WPLUS_GENERATED_INCLUDE_DIR}/core/wplus_core_export.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/wplus/core" COMPONENT Development)
