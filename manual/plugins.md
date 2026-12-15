[w+ manual](README.md) › [Settings, themes and plugins](settings-and-plugins.md) › Included plugins and tools

# Included plugins and tools

Most of w+ is built from plugins. **Plugins › Plugin Manager** lists them; each can be switched off, and many have a settings page under **View › Preferences › Plugins**.

## Formats

| Plugin | What it gives |
|---|---|
| JSON, YAML, XML and HTML, INI, TOML | colors, structure tree, folding, completion, checks, conversion ([Structured formats](structured-formats.md)) |
| Markdown | the rendered view, the Format toolbar, tables, HTML export ([Markdown](markdown.md)) |
| CSV | columns in colors, aligned, sorting, the table view, conversion ([CSV](structured-formats.md#csv)) |
| Log files | levels, time stamps, the log filter and statistics ([Logs](large-files-and-logs.md)) |
| HTTP Headers | colors and folding for HTTP requests and answers; long values broken at `;` or `,` |
| Programming Languages | about 35 languages: Batch, PowerShell, Shell, Python, PHP, JavaScript, TypeScript, CSS, C#, C/C++, Java, Go, Rust, SQL, Dockerfile, CMake, NSIS, YARA ... ([Programming](programming.md)) |
| Binary Formats | the parts of about 90 binary formats in colors ([Hex view](hex-and-binary.md)) |

The language of a document is chosen by its content and name; the **Language** menu sets it by hand.

## Text Tools

The **Tools** menu works on the selection; without one, encoders and decoders take the word or value at the cursor:

- **Encode/Decode**: Base64, URL, HTML entities, Quoted-Printable, JSON and C strings, `\uXXXX`, text to hex and back.
- **XOR, ROT, Base64 Alphabet...**: decodes obfuscated data; w+ can guess a XOR key, a ROT distance or an unusual Base64 alphabet, with a preview.
- **Show JWT...**: the header, payload and times of a JSON Web Token, decoded (not verified).
- **Pick Color...**: a color picker that inserts the chosen color as text.
- **Text Statistics...**: words, characters, lines and reading time of the selection or document.
- **Generate**: UUID/GUID, random text (also for passwords, from the system's secure random source), Lorem ipsum, date and time.
- **Convert**: Unix time ↔ date, number bases (decimal, hex, binary, octal), camelCase, PascalCase, snake_case, kebab-case, UPPER_CASE.

Example: a log contains `"payload":"eyJ1c2VyIjoiYW5uYSJ9"`. Select the value, **Tools › Encode/Decode › Base64 Decode**, and it reads `{"user":"anna"}`. A JSON-escaped value copied from a web page (`\u0026`, `\"`) becomes readable with **JSON String Unescape**. In a read-only document (a downloaded page, a large file, the reading view) the text stays as it is and the result opens in a new tab.

## Calculator

**Tools › Calculator** opens a programmer's calculator: C expressions with variables (`net = 1200`, then `net * 119 / 100`), hex and binary numbers (`0x1F40 * 2`, `1F40h`, `0b101`), casts (`(uchar)-1`), and the result shown in decimal, hex, octal and binary. `ans` is the last result, `cur` the cursor's offset, `sel` the selection; functions such as `ReadUInt(0x3C)` read values from the current file. `F8` copies the selection into it, `Shift+F8` replaces a selected expression by its result.

## Checksums

**Tools › Checksums...** computes CRC32, MD5, SHA-1, SHA-2, SHA-3 and BLAKE2 of the selection, the document or a file; **Compare Checksum...** checks against an expected value (pasted from a download page, for example). For programs there are imphash, Rich header hash, ssdeep and TLSH, which find related samples ([Forensics](forensics.md)).

## Archive Contents

**View › Tool Windows › Archive Contents** lists the files of ZIP, 7z, RAR, CAB, MSI, ISO, TAR, GZIP and many more, also inside installers. Double click opens a file read-only in a tab; the context menu extracts files or shows their details ([Archives](hex-and-binary.md#archives)). Archives are recognized by content: a `.docx`, `.jar`, `.apk` or a save game in ZIP format shows its files too.

## BadWord Filter

Hides words of your own list in the display: swear words, or passwords and customer names while you share your screen or record a video. Preferences › Plugins › BadWord Filter holds the list (one word or phrase per line) and the style: censored with `*` (the length stays visible) or blacked out. A key you hold down shows the real text for a moment. The file itself is never changed, and saving, copying and printing use the real text.

## Text Prediction

Grey suggestions while you type, learned from the words of the document itself: it completes words and offers the word that usually follows. `Tab` takes the suggestion, `Ctrl+Right` only its next word. Everything stays on your computer. The settings page decides whether it also works in Markdown and other formats and how often a phrase must occur before it is offered.

## Optional plugins

Two larger plugins are built separately and installed with **Plugin Manager › Install from File...**:

- **AI assistant**: a chat panel for Claude, ChatGPT, Gemini, Ollama and compatible servers, or Claude Code. It reads the open documents, their outline and errors, and proposes changes as a comparison that you accept or discard; it never writes on its own. API keys are kept in w+'s secret store. In [offline mode](online-and-offline.md) only local models are used.
- **Speech input**: voice commands and dictation with whisper.cpp, completely on your computer.
