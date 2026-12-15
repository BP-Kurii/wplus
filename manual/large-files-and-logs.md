[w+ manual](README.md) › Large files and logs

# Large files and logs

## Files of any size

w+ never reads a whole large file into memory. It edits a piece table on top of the file on disk and builds the line index in the background, so a file of many gigabytes is on screen at once and you can scroll, search and jump to the end before the index is finished.

- Files up to 8 MB are read into memory; larger ones stay on disk and are read in blocks.
- While a large file is being indexed it is read-only; the status bar shows the progress.
- Files above 256 MB open write-protected by default (**Edit › Read-Only** switches it off; the limit is in Preferences › Performance).
- w+ opens files in shared mode: a program that is still writing to the file is never blocked.
- Saving writes the changed pieces and the untouched parts of the original into a new file, which then replaces the old one.

Search, Find in Files, the log filter and the statistics stream through the file on worker threads; the window stays responsive.

## Logs

Log files get colors for levels, time stamps and stack traces, and error and warning lines are tinted.

![A log file with the log filter below it, dark theme](images/log.png)

**View › Tool Windows › Log Filter** (`Ctrl+Shift+L`) lists only the lines of the levels you tick, or lines containing a text, with their line numbers; a double click goes there. Lines that belong to an entry (a stack trace below an error) stay with it. Where entries start is found automatically; your own rules are in Preferences › Formatting › Log Files.

**View › Tool Windows › Log Statistics** groups entries with the same message (numbers, ids and times left out), with their level, count and first and last occurrence; "Show All Occurrences" lists one group in the filter.

## Follow mode

**View › Follow File (tail -f)** keeps the end of the file in view and loads what other programs append, in parts, also for huge files. Changes by other programs are otherwise shown in a bar above the document, which can reload the file or compare your version with the one on disk; documents without unsaved changes can be reloaded automatically (Preferences › General).
