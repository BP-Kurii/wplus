# w+ command line

<!-- Generated from src/cli/CliSpec.cpp by `wplus commands --markdown`; tst_cli checks that it is current. -->

w+ can be controlled from a terminal, a script or an AI tool such as Claude Code. A command goes to the running w+ the same way a second start hands over its files (one w+ per user): no second window opens, the command line waits for the answer, prints it and ends. If no w+ runs, it is started first (not with `--no-start`).

On Windows `wplus.exe` is a windowed program whose output never reaches a console; `wplus.com` next to it is the command line. Typed as `wplus` in a console, Windows takes `wplus.com` first.

## Safety

- The channel is a local socket (a named pipe on Windows) open only to the same user: no network port, so other users, other computers and web pages cannot reach it.
- Remote control can be switched off in Preferences > General > Command Line; then the channel only takes files to open.
- Passwords, keys and tokens in text that leaves w+ are replaced by placeholders (`«WPLUS_SECRET_1»`); words hidden by the BadWord filter come as `*`. Both on by default (the same preferences page). Placeholders sent back in text (edit insert/replace) are put back to their values.
- Every change is one undo step. Commands that may lose data (closing a document with unsaved changes, saving over another file) ask the user in w+ first.
- w+ shows each command in its status bar (except screenshot, so the picture does not show it).

## Answers

Text by default: a command that returns text prints it as it is, others print `name: value` lines (lists one line per entry). `--json` prints `{"ok": true, "result": ...}` or `{"ok": false, "error": "..."}`.

Lines and columns count from 1 (a column is a character, as in the status bar); offsets are bytes from 0.

Exit codes: 0 done, 1 w+ could not do it, 2 a mistake in the command line, 3 no w+ answered, 4 refused (remote control off, or the user said no).

## Options for every command

```
  --json          The answer as JSON ({"ok": true, "result": ...} or {"ok": false, "error": ...}).
  --doc <tab>     The document: an index from "doc list", a path or a file name (default: the active tab).
  --no-start      Fail instead of starting w+ when it does not run.
  --timeout <s>   How long to wait for w+ (default 120 seconds).
  --headless      Talk to the headless w+ (invisible, its own; started when needed, ends 15 minutes after
                  its last command or with "wplus quit --headless").
```

## Starting w+

```
  wplus [files...]           Opens files in the running w+ (or starts it). "file:line[:column]" goes there.
  --new-window               A w+ of its own, not the running one.
  --readonly                 Opens the files write-protected.
  --offline                  This session never goes to the Internet by itself (when it opens the window).
  --headless                 A w+ without a window for scripts: no session, no questions (see --headless above).
  -v, --version              Prints the version.
  -h, --help                 Prints this help.
```

## Commands

### help

```
wplus help [<command>]
```

The usage of all commands, or of one ("wplus help doc read").

- `<command>` (string): A command, e.g. "doc read".

Answered by the command line itself.

### commands

```
wplus commands [--markdown]
```

All commands; with --json as a machine-readable schema.

- `--markdown` (flag): CLI.md: the description of all commands.

Answered by the command line itself.

### version

```
wplus version
```

The version of w+.

Answered by the command line itself.

### context

```
wplus context [--doc <tab>]
```

What the user is looking at: the active document, caret, selection and visible lines.

One call for "what is open and where is the user": the document's name, path, language and state, the caret (line, column, offset), the selection with its text (up to 64 KiB), and the lines on screen.

- `--doc`: the document (default: the active tab).

Level: read.

### doc list

```
wplus doc list
```

The open tabs.

Index (from 0), name, path, language, size, modified, read-only and which one is active. --doc takes an index, a path or a name from this list.

Level: read.

### doc info

```
wplus doc info [--doc <tab>]
```

Details of a document: path, size, lines, encoding, line ending, language.

- `--doc`: the document (default: the active tab).

Level: read.

### doc read

```
wplus doc read [--lines <string>] [--from <string>] [--to <string>] [--offset <integer>] [--length <integer>] [--doc <tab>]
```

The text of a document, or a part of it.

Without a range the whole document (at most 4 MiB; larger ones need a range). Unsaved changes are included. Passwords and words hidden by the BadWord filter come masked unless masking is switched off.

- `--lines` (string): Whole lines "from-to" or one line "n" (from 1).
- `--from` (string): Start "line:column" (from 1), with --to.
- `--to` (string): End "line:column" (exclusive), with --from.
- `--offset` (integer): Start as a byte offset, with --length.
- `--length` (integer): Length in bytes, with --offset.
- `--doc`: the document (default: the active tab).

Level: read.

### doc open

```
wplus doc open <path> [--line <integer>] [--column <integer>] [--readonly] [--language <string>]
```

Opens a file (or switches to it), optionally at a line.

- `<path>` (string): The file; relative to the current folder.
- `--line` (integer): Puts the caret on this line (from 1).
- `--column` (integer): And this column (from 1).
- `--readonly` (flag): Opens it write-protected.
- `--language` (string): Treats it as this language (see "view languages").

Level: change.

### doc new

```
wplus doc new [--text <text>] [--language <string>]
```

A new document, optionally with text.

- `--text` (text): Its text ("-": standard input).
- `--language` (string): Its language (see "view languages").

Level: change.

### doc activate

```
wplus doc activate [--doc <tab>]
```

Switches to a tab (given with --doc).

- `--doc`: the document (default: the active tab).

Level: change.

### doc save

```
wplus doc save [--as <string>] [--doc <tab>]
```

Saves a document.

--as saves under a new name; w+ asks the user first if that file exists.

- `--as` (string): A new file name.
- `--doc`: the document (default: the active tab).

Level: change.

### doc close

```
wplus doc close [--doc <tab>]
```

Closes a tab.

A document with unsaved changes is only closed after the user agrees in w+.

- `--doc`: the document (default: the active tab).

Level: change.

### edit caret

```
wplus edit caret [--line <integer>] [--column <integer>] [--offset <integer>] [--doc <tab>]
```

The caret: shown without options, moved with them.

- `--line` (integer): Line (from 1).
- `--column` (integer): Column (from 1, characters).
- `--offset` (integer): A byte offset instead of line and column.
- `--doc`: the document (default: the active tab).

Level: change.

### edit select

```
wplus edit select [--lines <string>] [--from <string>] [--to <string>] [--offset <integer>] [--length <integer>] [--all] [--doc <tab>]
```

Selects a range.

- `--lines` (string): Whole lines "from-to" or one line "n" (from 1).
- `--from` (string): Start "line:column" (from 1), with --to.
- `--to` (string): End "line:column" (exclusive), with --from.
- `--offset` (integer): Start as a byte offset, with --length.
- `--length` (integer): Length in bytes, with --offset.
- `--all` (flag): The whole document.
- `--doc`: the document (default: the active tab).

Level: change.

### edit selection

```
wplus edit selection [--doc <tab>]
```

The selected text and where it is.

- `--doc`: the document (default: the active tab).

Level: read.

### edit insert

```
wplus edit insert <text> [--doc <tab>]
```

Types text at the caret (replacing the selection).

Line breaks follow the document's style. Placeholders of masked passwords («WPLUS_SECRET_n») are put back to their values.

- `<text>` (text): The text ("-": standard input).
- `--doc`: the document (default: the active tab).

Level: change.

### edit replace

```
wplus edit replace <text> [--lines <string>] [--from <string>] [--to <string>] [--offset <integer>] [--length <integer>] [--all] [--doc <tab>]
```

Replaces a range (default: the selection) with text.

One undo step. An empty text deletes the range. Do not send back text that came masked with '*' (BadWord): it would replace the real words.

- `<text>` (text): The new text ("-": standard input).
- `--lines` (string): Whole lines "from-to" or one line "n" (from 1).
- `--from` (string): Start "line:column" (from 1), with --to.
- `--to` (string): End "line:column" (exclusive), with --from.
- `--offset` (integer): Start as a byte offset, with --length.
- `--length` (integer): Length in bytes, with --offset.
- `--all` (flag): The whole document.
- `--doc`: the document (default: the active tab).

Level: change.

### edit copy

```
wplus edit copy [--doc <tab>]
```

Copies the selection to the clipboard.

- `--doc`: the document (default: the active tab).

Level: change.

### edit cut

```
wplus edit cut [--doc <tab>]
```

Cuts the selection to the clipboard.

- `--doc`: the document (default: the active tab).

Level: change.

### edit paste

```
wplus edit paste [--doc <tab>]
```

Pastes the clipboard at the caret.

- `--doc`: the document (default: the active tab).

Level: change.

### edit undo

```
wplus edit undo [--doc <tab>]
```

Undoes the last change.

- `--doc`: the document (default: the active tab).

Level: change.

### edit redo

```
wplus edit redo [--doc <tab>]
```

Redoes the last undone change.

- `--doc`: the document (default: the active tab).

Level: change.

### edit scroll

```
wplus edit scroll [--line <integer>] [--by <integer>] [--caret] [--doc <tab>]
```

Scrolls the view.

- `--line` (integer): This line at the top (from 1).
- `--by` (integer): By this many lines (negative: up).
- `--caret` (flag): To the caret.
- `--doc`: the document (default: the active tab).

Level: change.

### view mode

```
wplus view mode <mode> [--doc <tab>]
```

Text, reading, hex or graphic view.

text, reading (rendered, not editable; a click follows links), hex, split (text and hex side by side), graphic (the picture alone), beside (the picture next to the text or hex view), nographic.

- `<mode>` (string): text | reading | hex | split | graphic | beside | nographic
- `--doc`: the document (default: the active tab).

Level: change.

### view language

```
wplus view language [<language>] [--doc <tab>]
```

The language of a document: shown without a value, set with one.

"auto" detects it again, "text" is plain text.

- `<language>` (string): A language id (see "view languages"), auto or text.
- `--doc`: the document (default: the active tab).

Level: change.

### view languages

```
wplus view languages
```

The languages w+ knows (id and name).

Level: read.

### view zoom

```
wplus view zoom [<percent>] [--doc <tab>]
```

The zoom of a document's view: shown without a value.

- `<percent>` (integer): 40 to 400.
- `--doc`: the document (default: the active tab).

Level: change.

### run

```
wplus run [<command>] [--list]
```

Runs a menu command by its id ("run --list" lists them).

Every command of the menus has an id (the same as for keyboard shortcuts), e.g. "wrapWindowWidth", "toggleWhitespace", "format:json". Commands that open dialogs wait for the user.

- `<command>` (string): The command's id.
- `--list` (flag): Lists the commands with id, menu path and state.

Level: change.

### settings get

```
wplus settings get [<key>] [--defaults]
```

Shows settings: all, one key, or the keys starting with a prefix.

Keys as in the settings file, e.g. "editor/tabWidth", "view/wrapMode", "graphic/minimap". Some keys are read-only from outside (remote control, where secrets are kept); secrets are never settings.

- `<key>` (string): A key, or the start of keys ("editor", "graphic/").
- `--defaults` (flag): Also each value's default and access (full, read-only).

Level: read.

### settings set

```
wplus settings set <key> <value> [--temporary]
```

Changes a setting, permanently or for this session.

The value is read as the setting's type: true/false (on/off), numbers, text, a JSON array for lists. Values out of range are corrected like in the settings file; the answer shows the value now.

- `<key>` (string): The key (see "settings get").
- `<value>` (text): The new value ("-": standard input).
- `--temporary` (flag): Only until w+ ends (or "settings revert"): the restore point "temporary" is made first and applied again then.

Level: change.

### settings reset

```
wplus settings reset <key> [--temporary]
```

Sets settings back to their defaults.

A key ending in '/' resets every changeable key below it ("graphic/").

- `<key>` (string): A key or a prefix ending in '/'.
- `--temporary` (flag): Only until w+ ends (or "settings revert"): the restore point "temporary" is made first and applied again then.

Level: change.

### settings revert

```
wplus settings revert
```

Undoes the temporary changes now.

Level: change.

### settings keep

```
wplus settings keep
```

Keeps the temporary changes: they stay after w+ ends.

Level: change.

### profile list

```
wplus profile list
```

The saved settings profiles.

Level: read.

### profile show

```
wplus profile show <name>
```

The settings of a profile.

- `<name>` (string): The profile.

Level: read.

### profile save

```
wplus profile save <name> [--only <string>] [--overwrite]
```

Saves the current settings as a profile.

Profiles are JSON files in w+'s data folder (profiles/); read-only keys are left out.

- `<name>` (string): Letters, digits, space, '.', '_', '-'.
- `--only` (string): Only keys starting with these prefixes, comma-separated ("editor,view").
- `--overwrite` (flag): Replaces a profile of that name.

Level: change.

### profile load

```
wplus profile load <name> [--temporary]
```

Applies a profile's settings (the others stay).

- `<name>` (string): The profile.
- `--temporary` (flag): Only until w+ ends (or "settings revert"): the restore point "temporary" is made first and applied again then.

Level: change.

### profile delete

```
wplus profile delete <name>
```

Deletes a profile (w+ asks the user first).

- `<name>` (string): The profile.

Level: danger.

### restore list

```
wplus restore list
```

The restore points of the settings, newest first.

Level: read.

### restore create

```
wplus restore create [<name>] [--overwrite]
```

Remembers the current settings as a restore point.

Without a name: the date and time.

- `<name>` (string): Letters, digits, space, '.', '_', '-'.
- `--overwrite` (flag): Replaces a point of that name.

Level: change.

### restore apply

```
wplus restore apply <name>
```

Sets the settings back to a restore point.

Every changeable setting gets the point's value. The point stays ("temporary" goes).

- `<name>` (string): The restore point.

Level: change.

### restore delete

```
wplus restore delete <name>
```

Deletes a restore point (w+ asks the user first).

- `<name>` (string): The restore point.

Level: danger.

### issues syntax

```
wplus issues syntax [--hints] [--max <integer>] [--doc <tab>]
```

The syntax errors and warnings of a document (View > Syntax Errors).

Waits for the structure analysis. Hints (e.g. unknown variables) only with --hints.

- `--hints` (flag): Hints too.
- `--max` (integer): At most so many (default 1000).
- `--doc`: the document (default: the active tab).

Level: read.

### issues spelling

```
wplus issues spelling [--max <integer>] [--max-bytes <integer>] [--doc <tab>]
```

The spelling and grammar mistakes of a document (View > Spelling and Grammar Errors).

The same words and rules as the wavy lines; waits until the words are checked (at most 30 s). Each entry has suggestions.

- `--max` (integer): At most so many (default 1000).
- `--max-bytes` (integer): Only the first bytes of the document (default 16 MiB).
- `--doc`: the document (default: the active tab).

Level: read.

### spell check

```
wplus spell check <text> [--language <string>]
```

Checks words: the wrong ones with suggestions.

In the languages chosen in the preferences, or in one with --language (any installed dictionary).

- `<text>` (text): The text ("-": standard input).
- `--language` (string): A dictionary, e.g. "de" or "en-GB".

Level: read.

### search find

```
wplus search find <pattern> [--mode <string>] [--case] [--word] [--max <integer>] [--doc <tab>]
```

Finds text in a document (its current text, also unsaved).

- `<pattern>` (text): What to find.
- `--mode` (string): normal (default), extended (\n \t \0 ...) or regex.
- `--case` (flag): Match case.
- `--word` (flag): Whole words only.
- `--max` (integer): At most so many matches (default 1000).
- `--doc`: the document (default: the active tab).

Level: read.

### search files

```
wplus search files <pattern> [--mode <string>] [--case] [--word] [--max <integer>] [--folder <string>] [--filter <string>] [--no-subfolders]
```

Find in Files: a folder and its subfolders.

Open documents are searched as they are in w+ (with unsaved changes); binary files are skipped.

- `<pattern>` (text): What to find.
- `--mode` (string): normal (default), extended (\n \t \0 ...) or regex.
- `--case` (flag): Match case.
- `--word` (flag): Whole words only.
- `--max` (integer): At most so many matches (default 1000).
- `--folder` (string): The folder (default: the current one).
- `--filter` (string): File names, e.g. "*.txt;*.json" (default all).
- `--no-subfolders` (flag): Only the folder itself.

Level: read.

### search replace

```
wplus search replace <pattern> [<with>] [--mode <string>] [--case] [--word] [--doc <tab>]
```

Replaces every match in a document (one undo step).

- `<pattern>` (text): What to find.
- `<with>` (text): The replacement (regex: \1 ... for groups).
- `--mode` (string): normal (default), extended (\n \t \0 ...) or regex.
- `--case` (flag): Match case.
- `--word` (flag): Whole words only.
- `--doc`: the document (default: the active tab).

Level: change.

### compare open

```
wplus compare open <left> <right>
```

Compares two files in a compare tab (open documents as they are).

- `<left>` (string): The left file.
- `<right>` (string): The right file.

Level: change.

### compare diff

```
wplus compare diff [--compare <integer>] [--text]
```

The differences of a comparison: blocks with their lines on each side.

Lines count from 1. Kinds: changed, deleted (only left), inserted (only right). Byte comparisons and pictures have no line blocks.

- `--compare` (integer): The comparison's tab (default: the active one, else the only one).
- `--text` (flag): With the lines of each side (at most 200 per block).

Level: read.

### compare next

```
wplus compare next [--compare <integer>]
```

Goes to the next difference.

- `--compare` (integer): The comparison's tab (default: the active one, else the only one).

Level: change.

### compare prev

```
wplus compare prev [--compare <integer>]
```

Goes to the previous difference.

- `--compare` (integer): The comparison's tab (default: the active one, else the only one).

Level: change.

### compare copy

```
wplus compare copy [--to <string>] [--all] [--compare <integer>]
```

Copies the current difference (or everything) to the other side.

Like Ctrl+Left/Right in the Parallel menu; one undo step.

- `--to` (string): "right" or "left".
- `--all` (flag): The whole text.
- `--compare` (integer): The comparison's tab (default: the active one, else the only one).

Level: change.

### bytes read

```
wplus bytes read [--offset <integer>] [--length <integer>] [--dump] [--doc <tab>]
```

Bytes of a document as hex (default: the first 256).

- `--offset` (integer): Where to start (default 0).
- `--length` (integer): How many (default 256, at most 1 MiB).
- `--dump` (flag): As a hex dump with offsets and text instead of one hex string.
- `--doc`: the document (default: the active tab).

Level: read.

### bytes write

```
wplus bytes write <hex> [--offset <integer>] [--doc <tab>]
```

Overwrites bytes of a document (one undo step).

The bytes replace as many bytes at the offset; past the end they are appended.

- `<hex>` (text): The bytes as hex, e.g. "90 90 C3".
- `--offset` (integer): Where (required).
- `--doc`: the document (default: the active tab).

Level: change.

### re map

```
wplus re map [--doc <tab>]
```

A program's sections: addresses, file offsets, entry point (PE, ELF, Mach-O).

- `--doc`: the document (default: the active tab).

Level: read.

### re strings

```
wplus re strings [--min <integer>] [--max <integer>] [--no-utf16] [--contains <string>] [--doc <tab>]
```

The readable strings of a document (View > Strings).

- `--min` (integer): Characters at least (default 4).
- `--max` (integer): At most so many (default 1000).
- `--no-utf16` (flag): ASCII only.
- `--contains` (string): Only strings containing this (case ignored).
- `--doc`: the document (default: the active tab).

Level: read.

### re entropy

```
wplus re entropy [--blocks <integer>] [--doc <tab>]
```

The entropy of a document in blocks (bits per byte, 0-8).

- `--blocks` (integer): How many blocks (default 64).
- `--doc`: the document (default: the active tab).

Level: read.

### re disasm

```
wplus re disasm [--offset <integer>] [--address <string>] [--count <integer>] [--bits <integer>] [--doc <tab>]
```

x86/x64 instructions (Intel syntax) from an offset or address.

Programs give the mode and addresses; other files are read as 64-bit code at address 0 unless --bits says otherwise.

- `--offset` (integer): File offset (default: the entry point, else 0).
- `--address` (string): A virtual address instead (hex).
- `--count` (integer): Instructions (default 32, at most 5000).
- `--bits` (integer): 16, 32 or 64.
- `--doc`: the document (default: the active tab).

Level: read.

### re yara

```
wplus re yara <rules> [--doc <tab>]
```

Runs YARA rules over a document (w+'s own YARA subset).

- `<rules>` (string): The rules file.
- `--doc`: the document (default: the active tab).

Level: read.

### re patches

```
wplus re patches [--dif] [--doc <tab>]
```

The changed bytes against the file on disk (View > Patches).

- `--dif` (flag): As an IDA .dif text.
- `--doc`: the document (default: the active tab).

Level: read.

### re structure

```
wplus re structure [--max <integer>] [--offset <integer>] [--doc <tab>]
```

The binary format's parts of a document (sections and fields).

What the hex view and the data inspector show, with applied structures and templates; waits for the analysis.

- `--max` (integer): At most so many parts (default 2000).
- `--offset` (integer): Only the parts around this offset.
- `--doc`: the document (default: the active tab).

Level: read.

### re template

```
wplus re template <file> [--type <string>] [--offset <integer>] [--big-endian] [--max <integer>] [--apply] [--doc <tab>]
```

Runs a C structure or 010 template (.bt) over a document.

Read-only; with --apply the hex view shows it as a layer (View > Apply Structure / Template).

- `<file>` (string): The structure or template file.
- `--type` (string): One type of it at the offset (default: the whole template).
- `--offset` (integer): Where it starts (default 0).
- `--big-endian` (flag): Big endian.
- `--max` (integer): At most so many parts in the answer (default 2000).
- `--apply` (flag): Also show it in the hex view.
- `--doc`: the document (default: the active tab).

Level: read.

### doc outline

```
wplus doc outline [--max <integer>] [--doc <tab>]
```

The outline of a document: keys, sections, headings, functions with their lines.

As View > Outline builds it (structured formats and programming languages); waits for the analysis.

- `--max` (integer): At most so many entries (default 2000).
- `--doc`: the document (default: the active tab).

Level: read.

### doc query

```
wplus doc query <path> [--max <integer>] [--doc <tab>]
```

JSONPath or XPath on a document: the matching nodes with their lines.

JSONPath for JSON/YAML/TOML ("$.users[*].name", filters "[?(@.age > 30)]"), XPath for XML/HTML ("//item[@id='3']/name"); the same subsets as the find dialog's Structure path.

- `<path>` (text): The JSONPath or XPath.
- `--max` (integer): At most so many matches (default 1000).
- `--doc`: the document (default: the active tab).

Level: read.

### propose

```
wplus propose <text> [--lines <string>] [--from <string>] [--to <string>] [--offset <integer>] [--length <integer>] [--all] [--title <string>] [--wait] [--doc <tab>]
```

Proposes a change: a comparison the user takes or discards.

Replaces a range (default: the selection, else the whole document) in a working copy shown beside the document; nothing changes until the user takes it (Take All). With --wait the answer says which.

- `<text>` (text): The proposed text ("-": standard input).
- `--lines` (string): Whole lines "from-to" or one line "n" (from 1).
- `--from` (string): Start "line:column" (from 1), with --to.
- `--to` (string): End "line:column" (exclusive), with --from.
- `--offset` (integer): Start as a byte offset, with --length.
- `--length` (integer): Length in bytes, with --offset.
- `--all` (flag): The whole document.
- `--title` (string): The comparison's title (default "Proposal").
- `--wait` (flag): Wait until the user took or discarded it (up to --timeout).
- `--doc`: the document (default: the active tab).

Level: change.

### point

```
wplus point [--lines <string>] [--from <string>] [--to <string>] [--offset <integer>] [--length <integer>] [--note <text>] [--clear] [--doc <tab>]
```

Points the user at a range: framed, with a note, scrolled into view.

Does not change the text, the selection or the user's highlights. It goes with Escape, an edit inside it, the next point or --clear. Without a range: the caret.

- `--lines` (string): Whole lines "from-to" or one line "n" (from 1).
- `--from` (string): Start "line:column" (from 1), with --to.
- `--to` (string): End "line:column" (exclusive), with --from.
- `--offset` (integer): Start as a byte offset, with --length.
- `--length` (integer): Length in bytes, with --offset.
- `--note` (text): A note shown beside it.
- `--clear` (flag): Removes the pointer.
- `--doc`: the document (default: the active tab).

Level: change.

### screenshot

```
wplus screenshot [--file <string>] [--view] [--doc <tab>]
```

A picture (PNG) of the window or of a document's view.

Refused while a password or secret would be in the picture (when masking is on, as for text).

- `--file` (string): Where to write the PNG (with --json without it: base64 in the answer).
- `--view` (flag): Only the document's view, not the whole window.
- `--doc`: the document (default: the active tab).

Level: read.

### wait

```
wplus wait [--idle] [--seconds <integer>]
```

Waits until w+ is idle: documents indexed, analyses and checks done.

Useful after opening files or editing, before reading errors or structure.

- `--idle` (flag): Until nothing runs in the background (the default).
- `--seconds` (integer): At most so long (default 60).

Level: read.

### watch

```
wplus watch [--events <string>] [--count <integer>] [--seconds <integer>]
```

Prints what happens in w+ as it happens (one line per event).

Events: opened, closed, activated, edited, saved, modified, caret, selection, settings. Ends after --count events, --seconds, or Ctrl+C.

- `--events` (string): Only these, comma-separated (default all but caret and selection).
- `--count` (integer): Stop after so many events.
- `--seconds` (integer): Stop after so long.

Level: read.

### quit

```
wplus quit
```

Ends w+.

The window asks about unsaved changes as when closing it; a headless w+ (--headless) ends at once and drops unsaved changes.

Level: danger.

### mcp

```
wplus mcp [--tools <string>]
```

An MCP server on standard input/output: every command as a tool.

For AI agents (Claude Code: "claude mcp add wplus -- wplus mcp"). Each tool call is one command with the same rules (masking, questions to the user). With --headless the tools use the headless w+.

- `--tools` (string): Only these tools, comma-separated; "*" at the end matches the rest ("re_*,doc_query").

Answered by the command line itself.

### batch

```
wplus batch <file> [--keep-going]
```

Runs the command lines of a file, one per line.

Lines as on the command line without "wplus" (quotes as in a shell); empty lines and lines starting with # are skipped. Stops at the first failure unless --keep-going; the exit code is the first failure's.

- `<file>` (string): The file ("-": standard input).
- `--keep-going` (flag): Go on after a failure.

Answered by the command line itself.

### plugin list

```
wplus plugin list
```

The commands of the active plugins.

Level: read.

### plugin run

```
wplus plugin run <name> [<input>]
```

Runs a plugin's command.

What the input means is up to the command (see "wplus plugin list").

- `<name>` (string): The command, e.g. "checksum".
- `<input>` (text): Its input ("-": standard input).

Level: change.

