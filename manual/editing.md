[w+ manual](README.md) › Search, editing and notes

# Search, editing and notes

## Find and replace

**Search › Find** (`Ctrl+F`) and **Replace** (`Ctrl+H`) have three modes: normal, extended (`\n`, `\r`, `\t`, `\0`, `\x..`) and regular expressions, plus "Structure path" for JSONPath and XPath. **Find in Files** (`Ctrl+Shift+F`) searches a folder with a filter such as `*.txt;*.md`, and also the open documents with their unsaved changes; **Replace in Files** is there too. The results stay in **Search › Search Results** and follow your edits.

`Ctrl+F3` finds the selected text, `F3` / `Shift+F3` the next and previous match. The status bar counts how often the selection occurs in the whole document.

## Several cursors

- `Alt+Click` adds a cursor, `Alt+Drag` selects a column.
- `Ctrl+Alt+Up` / `Down` adds a cursor in the line above or below.
- `Ctrl+D` adds the next occurrence of the selection.

Typing, deleting and pasting then happen at every cursor, as one undo step.

## Lines and text

**Edit › Line Operations** duplicates, moves, joins, sorts, reverses and deletes lines and removes duplicates; **Edit › Comment** toggles line comments (`Ctrl+/`). **Edit › Convert Case** and the **Tools** menu (encode/decode Base64, URL, HTML entities, JSON/C strings, JWT, UUIDs, number bases, camelCase/snake_case, Unix time) work on the selection. **Tools › Calculate Selection** (`Shift+F8`) evaluates an expression; the calculator panel keeps variables.

Every character is kept: control characters show as small blocks (`NUL`, `ESC` ...), bytes that are invalid in the file's encoding as `xE4`, and both are saved back unchanged. **View › Invisible Characters** shows spaces, tabs and line endings.

## Bookmarks, highlights, notes

- **Bookmarks**: `Ctrl+F2` sets one, `F2` / `Shift+F2` go to the next or previous.
- **Highlights**: `Alt+1` to `Alt+5` color the selection in one of five colors; **Highlight All Occurrences** colors every match.
- **Notes** (`Ctrl+Alt+M`): comments beside the text, shown in a column next to the minimap. They are kept in `.notes.wplus` files, never in the file itself, and found again when the file changes.
- **Markers** (`Ctrl+Alt+K`): colored marks with a text that are also printed.

**Search › Navigate Back / Forward** (`Alt+Left` / `Alt+Right`) returns to earlier places.

## Macros

**Macro › Start Recording** (`Ctrl+Shift+R`) records keys, menu commands and searches; **Play Back** (`Ctrl+Shift+E`) repeats them. Saved macros become commands of their own, for every file, for a project or a folder, and can run programs.
