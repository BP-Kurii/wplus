# w+

w+ (W Plus) is a fast, clear editor for plain-text files: Markdown, JSON, YAML, INI, TOML,
XML/HTML, logs, CSV, configuration files and source code, with a hex view for everything else.
It is an editor, not an IDE: it starts in a fraction of a second, also with many tabs from the
last session, and opens files of many gigabytes at once.

w+ runs on Windows and Linux. It is written in C++ with Qt 6; the editor widget is its own.

![w+ showing a JSON file with its outline and the path of the cursor](manual/images/json.png)

## What it does

- **[Structured formats](manual/structured-formats.md)**: colors per token kind, folding, the
  enclosing block tinted, the path at the cursor in the status bar (`$.members[2].email`, XPath,
  INI section), an outline, JSONPath/XPath queries, completion of keys learned from the file or a
  JSON Schema / XSD, conversion between formats, and syntax errors marked where they are.
- **[Markdown](manual/markdown.md)** shown rendered (headings, links, images, task lists, tables,
  alerts), still edited as text; printed and exported as PDF or HTML.
- **[Large files and logs](manual/large-files-and-logs.md)**: never loaded whole; a piece table
  over the file on disk and a line index built in the background. Search, log filter and
  statistics stream through the file. "Follow" works like `tail -f`.
- **Every byte is kept**: control characters and bytes invalid in the encoding are shown and saved
  back unchanged. Encodings are detected (UTF-8/16/32, single-byte code pages, DOS, EBCDIC).
- **[Search and editing](manual/editing.md)**: find and replace (normal, extended, regular
  expressions), Find in Files, several cursors, a command palette, macros, bookmarks, highlights
  and notes kept beside the file.
- **[Compare](manual/compare.md)** files and folders side by side, text or bytes; Git blame and
  history through the installed `git`.
- **[Hex view](manual/hex-and-binary.md)** with a data inspector, binary formats described in JSON
  (about 90 included), C structures and 010 Editor templates, strings, entropy, an x86/x64
  disassembler, YARA rules, archive contents (ZIP, 7z, RAR, CAB, MSI, ISO/UDF, TAR and compressed
  streams, installers) with its own decoders.
- **[API requests](manual/api-requests.md)** (REST) with environments, secrets kept in the
  system's keychain or an encrypted vault, OAuth2, import from Postman and OpenAPI.
- **Spell checking** with Hunspell dictionaries (German and English included), read without an
  extra library.
- **[Command line](manual/command-line.md)** (`wplus`): control the running w+ from scripts and
  AI tools, also as an MCP server.
- **[Plugins, themes and settings](manual/settings-and-plugins.md)**: formats, languages and tools
  are plugins against a small header-only API; programming languages and binary formats can also
  be described in JSON. Light and dark themes and your own, settings per document type, a portable
  mode.
- Translated into English, German, Spanish, French, Italian, Polish, Russian, Japanese, Chinese
  (Simplified and Traditional), Danish and Dutch.

## Screenshots

| | |
|---|---|
| [![Markdown](manual/images/markdown.png)](manual/markdown.md) | [![Hex view](manual/images/hex.png)](manual/hex-and-binary.md) |
| Markdown, rendered while you edit it | An ELF program in the hex view with its parts and the data inspector |
| [![Compare](manual/images/compare.png)](manual/compare.md) | [![Log filter](manual/images/log.png)](manual/large-files-and-logs.md) |
| Two versions of a file compared | A log with the log filter, dark theme |

More in the [manual](manual/README.md).

## Building

Requirements: a C++20 compiler (MSVC 2022+, GCC 13+), CMake 3.25+, Ninja (Linux) and Qt 6.8 or
newer (Core, Gui, Widgets, Network, PrintSupport, LinguistTools; DBus on Linux). It is built and
tested with Qt 6.8 and 6.10; nothing Qt deprecated up to 6.8 may be used
(`QT_DISABLE_DEPRECATED_UP_TO`). Plugins of your own: build them with Qt 6.8, then they load into
every w+ (Qt refuses plugins built with a newer Qt than the program).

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
`dist/`.

The graphic view (pictures and videos, image comparison) comes from
[LoupeMediaBox](https://github.com/BP-Kurii/LoupeMediaBox), a separate library. Clone it next to
w+, so that the two folders are `wplus` and `LoupeMediaBox` side by side, and the build finds it
by itself; elsewhere, give its folder with `-DWPLUS_LOUPEMEDIABOX_DIR=<path>`. Without it w+ is
built without the graphic view.

```
git clone https://github.com/BP-Kurii/LoupeMediaBox.git
git clone https://github.com/BP-Kurii/wplus.git
```

`plugins-extra/` holds optional plugins with their own CMake projects (speech input with
whisper.cpp, an AI assistant panel); they are not part of the w+ build.

## License

w+ is licensed under the [Apache License 2.0](LICENSE). It uses Qt under the GNU LGPL v3
(linked dynamically) and a few other components under their own licenses; see
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and the `licenses` folder.

Copyright 2026 Patrick Baumgartner.
