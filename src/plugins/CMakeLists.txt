# The plugins that come with w+. They use only the public API in
# src/pluginapi. Each one is built twice from the same code:
# - wplus_<name>_static: a static library the tests link directly;
# - wplus_<name>: a plugin library of its own in <program>/plugins (meta/<name>.json holds
#   its id, name and load order), found and loaded at run time like an external plugin.
# wplus_builtin_plugins links all static libraries (for tests).

get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_multi_config)
    set(_plugin_dir "${CMAKE_BINARY_DIR}/$<CONFIG>/plugins")
else()
    set(_plugin_dir "${CMAKE_BINARY_DIR}/plugins")
endif()
# Installed next to the program on Windows, under lib/wplus on Linux (see PluginManager).
if(WIN32)
    set(WPLUS_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/plugins" CACHE INTERNAL "")
else()
    set(WPLUS_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/wplus/plugins" CACHE INTERNAL "")
endif()

add_library(wplus_builtin_plugins INTERFACE)
add_custom_target(wplus_bundled_plugins) # builds every plugin library
set_property(GLOBAL PROPERTY WPLUS_BUNDLED_PLUGIN_TARGETS "")

# wplus_bundled_plugin(<name> <class> <header> <sources>...)
function(wplus_bundled_plugin name class header)
    set(static wplus_${name}_static)
    add_library(${static} STATIC ${ARGN})
    # Hidden symbols: each plugin library exports only its Qt plugin entry points, so the
    # copies of shared code (JsonFormat in INI, YAML and XML) never bind to each other on Linux.
    set_target_properties(${static} PROPERTIES POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_include_directories(${static} PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(${static} PUBLIC wplus_pluginapi Qt6::Widgets)
    target_link_libraries(wplus_builtin_plugins INTERFACE ${static})

    set(WPLUS_PLUGIN_TARGET wplus_${name})
    set(WPLUS_PLUGIN_CLASS ${class})
    set(WPLUS_PLUGIN_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/${header}")
    set(WPLUS_PLUGIN_META "${CMAKE_CURRENT_SOURCE_DIR}/meta/${name}.json")
    configure_file(PluginModule.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/wplus_${name}_module.cpp" @ONLY)
    add_library(wplus_${name} MODULE "${CMAKE_CURRENT_BINARY_DIR}/wplus_${name}_module.cpp")
    target_link_libraries(wplus_${name} PRIVATE ${static})
    if(TARGET wplus_not_running) # never new plugins beside a running, old w+
        add_dependencies(wplus_${name} wplus_not_running)
    endif()
    set_target_properties(wplus_${name} PROPERTIES
        PREFIX "" # wplus_json.so, not libwplus_json.so
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
        LIBRARY_OUTPUT_DIRECTORY "${_plugin_dir}"
        RUNTIME_OUTPUT_DIRECTORY "${_plugin_dir}")
    add_dependencies(wplus_bundled_plugins wplus_${name})
    install(TARGETS wplus_${name} LIBRARY DESTINATION "${WPLUS_PLUGIN_INSTALL_DIR}" COMPONENT Runtime)
    set_property(GLOBAL APPEND PROPERTY WPLUS_BUNDLED_PLUGIN_TARGETS ${static})
endfunction()

wplus_bundled_plugin(badwordfilter wplus::BadWordFilterPlugin BadWordFilterPlugin.h
    BadWordFilterPlugin.cpp BadWordFilterPlugin.h)
wplus_bundled_plugin(converter wplus::ConverterPlugin ConverterPlugin.h
    ConverterPlugin.cpp ConverterPlugin.h TextTools.cpp TextTools.h)
wplus_bundled_plugin(textprediction wplus::TextPredictionPlugin TextPredictionPlugin.h
    TextPredictionPlugin.cpp TextPredictionPlugin.h)
wplus_bundled_plugin(checksums wplus::ChecksumPlugin ChecksumPlugin.h
    ChecksumPlugin.cpp ChecksumPlugin.h AnalysisHashes.cpp AnalysisHashes.h PeOrdinals.h)
wplus_bundled_plugin(json wplus::JsonPlugin JsonPlugin.h
    JsonPlugin.cpp JsonPlugin.h JsonData.cpp JsonData.h SimpleSettingsPage.h)
# INI, YAML and XML use JsonFormat::predictNext; each library gets its own copy.
wplus_bundled_plugin(ini wplus::IniPlugin IniPlugin.h
    IniPlugin.cpp IniPlugin.h IniData.cpp IniData.h)
target_link_libraries(wplus_ini_static PUBLIC wplus_json_static)
wplus_bundled_plugin(toml wplus::TomlPlugin TomlPlugin.h
    TomlPlugin.cpp TomlPlugin.h TomlParse.cpp TomlParse.h)
wplus_bundled_plugin(markdown wplus::MarkdownPlugin MarkdownPlugin.h
    MarkdownPlugin.cpp MarkdownPlugin.h MarkdownEmoji.h MarkdownHtml.cpp MarkdownHtml.h MarkdownTable.cpp MarkdownTable.h)
wplus_bundled_plugin(yaml wplus::YamlPlugin YamlPlugin.h
    YamlPlugin.cpp YamlPlugin.h YamlData.cpp YamlData.h)
target_link_libraries(wplus_yaml_static PUBLIC wplus_json_static)
wplus_bundled_plugin(xml wplus::XmlPlugin XmlPlugin.h
    XmlPlugin.cpp XmlPlugin.h XmlData.cpp XmlData.h)
target_link_libraries(wplus_xml_static PUBLIC wplus_json_static)
wplus_bundled_plugin(httpheaders wplus::HttpHeadersPlugin HttpHeadersPlugin.h
    HttpHeadersPlugin.cpp HttpHeadersPlugin.h)
wplus_bundled_plugin(log wplus::LogPlugin LogPlugin.h
    LogPlugin.cpp LogPlugin.h)
wplus_bundled_plugin(csv wplus::CsvPlugin CsvPlugin.h
    CsvPlugin.cpp CsvPlugin.h)
wplus_bundled_plugin(binaryformats wplus::binary::BinaryFormatsPlugin binary/BinaryFormats.h
    binary/BinaryFormats.h binary/BinaryFormatsPlugin.cpp binary/DescribedFormat.cpp
    binary/JpegFormat.cpp binary/PeFormat.cpp binary/RegionBuilder.cpp binary/RegionBuilder.h)
wplus_bundled_plugin(archives wplus::archives::ArchivesPlugin archives/ArchivesPlugin.h
    archives/ArchiveData.cpp archives/ArchiveData.h archives/ArchiveExtract.cpp archives/ArchiveExtract.h
    archives/ArchiveInfo.cpp archives/ArchiveInfo.h archives/ArchiveInput.h archives/ArchiveList.cpp archives/ArchiveList.h
    archives/NsisScript.cpp archives/NsisScript.h
    archives/ArchivesPlugin.cpp archives/ArchivesPlugin.h archives/Bzip2.cpp archives/Bzip2.h archives/Zstd.cpp archives/Zstd.h archives/Lzx.cpp archives/Lzx.h archives/Lz4.cpp archives/Lz4.h archives/Ppmd.cpp archives/Ppmd.h archives/Quantum.cpp archives/Quantum.h
    archives/CompoundFile.cpp archives/CompoundFile.h archives/DiscImage.cpp archives/DiscImage.h
    archives/LhaArj.cpp archives/LhaArj.h archives/Lzh.cpp archives/Lzh.h
    archives/Inflate.cpp archives/Inflate.h archives/Lzma.cpp archives/Lzma.h archives/SevenZip.cpp archives/SevenZip.h
    archives/ExternalTools.cpp archives/ExternalTools.h)
wplus_bundled_plugin(languages wplus::languages::LanguagesPlugin languages/LanguagesPlugin.h
    languages/DescribedLanguage.cpp languages/DescribedLanguage.h
    languages/LanguagesPlugin.cpp languages/LanguagesPlugin.h
    languages/ProgramIndex.cpp languages/ProgramIndex.h
    languages/ScriptChecks.cpp languages/ScriptChecks.h)

# The built-in language descriptions, read at run time like the user's own.
file(GLOB WPLUS_LANGUAGE_DESCRIPTIONS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "languages/descriptions/*.json" "languages/descriptions/commands/*.json" "languages/descriptions/programs/*.json")
qt_add_resources(wplus_languages_static "language_descriptions"
    PREFIX "/languages"
    BASE "languages/descriptions"
    FILES ${WPLUS_LANGUAGE_DESCRIPTIONS})
# The built-in binary format descriptions, read at run time like the user's own.
file(GLOB WPLUS_BINARY_FORMATS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "binary/formats/*.json")
qt_add_resources(wplus_binaryformats_static "binary_formats"
    PREFIX "/binary-formats"
    BASE "binary/formats"
    FILES ${WPLUS_BINARY_FORMATS})
