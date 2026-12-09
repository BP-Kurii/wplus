# w+

w+ (W Plus) is a fast, clear editor for plain-text files: Markdown, JSON, YAML, INI, TOML,
XML/HTML, logs, CSV, configuration files and source code, with a hex view for everything else.
It is an editor, not an IDE: it starts in a fraction of a second, also with many tabs from the
last session, and opens files of many gigabytes at once.

w+ runs on Windows and Linux. It is written in C++ with Qt 6; the editor widget is its own.

## What it does

- **Structured formats**: colors per token kind, folding, the enclosing block tinted, the path at
  the caret in the status bar (`$.users[3].name`, XPath, INI section), an outline, JSONPath/XPath
  queries, completion of keys learned from the file or a JSON Schema / XSD, and syntax errors
  marked where they are.
- **Markdown** shown rendered (headings, links, images, task lists, tables), still edited as text.
- **Large files**: never loaded whole; a piece table over the file on disk and a line index built
  in the background. Search, log filter and statistics stream through the file. "Follow" works like
  `tail -f`.
- **Every byte is kept**: control characters and bytes invalid in the encoding are shown and saved
  back unchanged. Encodings are detected (UTF-8/16/32, single-byte code pages, DOS, EBCDIC).
- **Search and replace** (normal, extended, regular expressions), Find in Files, several cursors,
  a command palette, macros, bookmarks, notes.
- **Compare** files and folders side by side, text or bytes; Git blame and history through the
  installed `git`.
- **Hex view** with a data inspector, binary formats described in JSON (about 90 included),
  C structures and 010 Editor templates, strings, entropy, an x86/x64 disassembler, YARA rules,
  archive contents (ZIP, 7z, RAR, CAB, MSI, ISO/UDF, TAR and compressed streams, installers)
  with its own decoders.
- **API requests** (REST) with environments, secrets kept in the system's keychain or an
  encrypted vault, OAuth2, import from Postman and OpenAPI.
- **Spell checking** with Hunspell dictionaries (German and English included), read without an
  extra library.
- **Command line** (`wplus`): control the running w+ from scripts and tools, also as an MCP server.
- **Plugins**: formats, languages and tools are plugins against a small header-only API
  (`src/pluginapi/wplus/PluginApi.h`).
- Translated into English, German, Spanish, French, Italian, Polish, Russian and Japanese.

## Building

Requirements: a C++20 compiler (MSVC 2022+, GCC 13+), CMake 3.25+, Ninja (Linux) and Qt 6.8 or
newer (Core, Gui, Widgets, Network, PrintSupport, LinguistTools; DBus on Linux).

Windows (Visual Studio, Qt in `C:/Qt/6.8.3/msvc2022_64`):

```
cmake --preset windows
cmake --build --preset windows
ctest --preset windows
```

Linux:

```
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<Qt>/6.8.3/gcc_64
cmake --build build/linux
QT_QPA_PLATFORM=offscreen ctest --test-dir build/linux -j 8
```

Release packages: `create_release.bat` (Windows) and `create_release.sh` (Linux) write ZIPs to
`dist/`. The graphic view needs the separate LoupeMediaBox library (`-DWPLUS_LOUPEMEDIABOX_DIR`);
without it w+ is built without that view.

`plugins-extra/` holds optional plugins with their own CMake projects (speech input with
whisper.cpp, an AI assistant panel); they are not part of the w+ build.

## License

w+ is licensed under the [Apache License 2.0](LICENSE). It uses Qt under the GNU LGPL v3
(linked dynamically) and a few other components under their own licenses; see
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and the `licenses` folder.

Copyright 2026 Patrick Baumgartner.
