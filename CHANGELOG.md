# Changelog

All notable changes to w+ are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/). Plugins built for the plugin API of an older
1.x version keep working.

## [1.1.0] - 2026-12-15

### Added
- Files on servers: **File › Open Address** and `Ctrl+Shift+Click` on links open files on
  FTP, FTPS (TLS) and SFTP servers; saving uploads them again. Files the server does not
  allow to be written open read-only; a failed upload leaves the document unsaved. SFTP uses
  the installed OpenSSH `sftp` with your keys and configuration; its questions (host key,
  password, passphrase) appear in w+. Passwords are kept only until w+ ends.
- Web sources: `Ctrl+Shift+Click` on a web link and **File › Open Address** download a page
  or file and open its source read-only; relative links in it lead to the same server, and
  `href`/`src` in HTML are clickable.
- **View › Reading View** (`Ctrl+Alt+R`): formatted, wrapped, read-only reading without
  caret or marks; links open with a plain click.
- **Help › User Manual** (`F1`) opens the manual in a window of its own, with contents,
  a search through all pages, Back/Forward and links that stay in the window.
- The manual is much larger: breadcrumbs on every page, new pages on views, JSONPath/XPath
  queries, the included plugins, online and offline mode, and eight pages on areas of use
  (programming, data and configuration, writing, presenting, logs and operations, forensics,
  reverse engineering, API testing), with new screenshots.
- NSIS installers: Archive Contents shows the installer's script, decompiled, as the entry
  `[NSIS].nsi` (sections, functions, registry and file operations, calls and jumps).
- Formatted view for HTML pages written on one line: block elements on rows of their own,
  scripts and styles formatted by their language.
- **Preferences › Plugins**: install a plugin from a file and remove the plugins you
  installed yourself.
- Parameter names of calls (inlay hints) on every line, or only on the caret's line.
- Fuzzing of every reader of foreign files (archives, decoders, binary formats, programs,
  the disassembler, encodings, text formats, languages, YARA rules, templates, symbol and
  patch files, FTP replies); found problems are replayed in every build.

### Changed
- **View › Formatted View** (`Ctrl+Shift+M`) is its own command at the top of the View
  menu (before: "Format Automatically" under Word Wrap).
- Markdown: bold, italic, strikethrough and code over several lines of a paragraph are
  rendered; tables, code blocks, quotes and alerts are dark on dark themes; the mouse wheel
  moves past tall images and headings in steps of one line.
- Text Tools put their result into a new tab when the document is read-only.
- w+ builds with Qt 6.8 and every newer Qt 6 (tested with 6.8 and 6.10); plugins built
  with Qt 6.8 load into every w+.

### Security
- Files from elsewhere start nothing and reach no other computer by themselves: Git runs
  protected from a repository's own configuration (Preferences › Git, on by default); no
  images, schemas or export files from other computers; schema downloads from unknown
  servers only after asking; unusual link schemes ask first; HTML export without scripts.
- The AI assistant shows no pictures by itself, sends secrets only from visible text and
  runs Git protected as well.
- Windows: no DLLs from the current folder; the remote-control pipe checks its owner.
- Archives: entry names that look like command-line options are never passed to unpacking
  programs as such; more bounds checks in TAR, LZ4 and the spelling dictionaries.
- Build hardening: Control Flow Guard and CET with MSVC, stack protector, fortify and
  RELRO with GCC/Clang.
- Deeply nested YARA rules and binary templates stop with an error instead of running out
  of stack, also in Windows debug builds.

### Fixed
- Long single-line scripts (large web pages) no longer freeze w+.
- A double-click on another script line no longer selects the wrong word.
- Decoders and readers fixed by fuzzing: Quantum and PPMd archives, binary format
  descriptions, program headers, YAML flow loops and alias bombs.

## [1.0.0] - 2026-12-09

First public release: the editor with its own editor widget, formatted views for Markdown,
JSON, YAML, XML/HTML, INI, TOML and CSV, structure and schemas, search and replace, compare,
hex view and binary formats, archives, about 35 programming languages, the API menu, Git,
macros, the command line and plugins; in English, German, Spanish, French, Italian, Polish,
Russian, Japanese, Chinese (simplified and traditional), Danish and Dutch.

[1.1.0]: https://github.com/BP-Kurii/wplus/releases/tag/v1.1.0
[1.0.0]: https://github.com/BP-Kurii/wplus/releases/tag/v1.0.0-build16
