[w+ manual](README.md) › [Areas of use](use-cases.md) › Logs and operations

# Logs and operations

Servers, services and build pipelines produce logs of many gigabytes and configuration in a dozen formats. w+ opens them at once and keeps the window responsive.

## A huge log

1. Open it: a file of 20 GB is on screen at once. While the line index is built in the background the file is read-only.
2. `Ctrl+End` jumps to the end; **View › Follow File (tail -f)** keeps showing what is appended.
3. **View › Tool Windows › Log Filter** (`Ctrl+Shift+L`): tick the levels (errors and warnings) or type a text; only those entries are listed, stack traces stay with their entry. A double click jumps to the line.
4. **Log Statistics** groups the same message (numbers, ids and times left out): which error happened how often, first and last time.

w+ never blocks the program that writes the log.

## Searching

**Search › Find** with regular expressions streams through the whole file; **Find All** lists the matches. **Find in Files** searches a folder of logs (`*.log;*.txt`). To collect the matching lines, **Bookmark All** in the find dialog, then **Search › Bookmarks › Copy Bookmarked Lines** and paste them into a new document (`Ctrl+N`).

## Configuration

- Compare the configuration of two servers with **File › Compare With**, or whole folders with **File › Compare Folders**.
- `.conf` files are recognized as JSON-, INI- or XML-like by their content.
- Docker Compose files, GitHub and GitLab pipelines, `appsettings.json` and other configuration files are checked against their schema; the common schemas come with w+.
- Line endings (`CRLF`/`LF`) and encodings are shown in the status bar and can be converted (**Edit › Line Endings**, **Encoding › Convert To**).

## Remote files

Files on network shares (`\\server\share` on Windows, mounted folders on Linux) open like local ones. Changes by other programs are announced in a bar above the document; unchanged documents can be reloaded automatically.

More on [Large files and logs](large-files-and-logs.md).
