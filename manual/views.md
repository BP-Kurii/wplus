[w+ manual](README.md) › Views

# Views

The same document can be shown in several ways. The views only change what you see; the file stays as it is until you edit and save it.

## Formatted view and raw text

**View › Formatted View** (`Ctrl+Shift+M`) is on by default. It renders Markdown (headings without `#`, images, check boxes, tables), and it lays out minified JSON, XML, HTML, CSS and JavaScript indented, as if they were pretty-printed, and aligns the columns of CSV files.

Switch it off to see the **raw text**: every character exactly as it is in the file, Markdown with all its markup, a minified file on its one long line. The same keys switch back. The setting can differ per document type (Preferences › Formatting › Document Types), so for example Markdown can open rendered and JSON raw.

Even in the formatted view, the line with the cursor shows its Markdown markup, so you can always see and edit what is really there.

## Reading view

**View › Reading View** (`Ctrl+Alt+R`) is for reading only: no cursor, no markup at all, a plain click follows a link, the keys scroll like in a browser. Check boxes can still be ticked. Details are in [Markdown](markdown.md#reading-view).

## Hex view

**View › Hex View** (`Ctrl+Shift+H`) shows the bytes, **Text and Hex Side by Side** both views of the same document. See [Hex view and binary files](hex-and-binary.md).

## Graphic view

Pictures (PNG, JPEG, GIF, BMP, WebP, TIFF, HEIF/AVIF, Photoshop, icons, SVG ...) and videos open in the **graphic view**, recognized by their content; the bytes stay available in the hex view behind it. The graphic view is a separate module: builds without it show pictures in the hex view. **View › Graphic View** (`Ctrl+Alt+G`) shows any document as a picture (an SVG you are editing, for example), **Graphic and Text/Hex Side by Side** shows the picture next to the text and updates it while you type. **View › Image** zooms, rotates, mirrors, adjusts brightness, contrast and colors (only the view, not the file), sets markers and copies the picture; a toolbar with the same commands appears while a picture is shown. Two pictures can be compared on layers or side by side ([Comparing files](compare.md)).

## More ways to look at a file

- **View › Split Editor** shows two parts of the same document one above the other.
- **View › Word Wrap**: off, at the window width or at the page width (the grey guide line).
- **View › Invisible Characters** shows spaces, tabs, line endings and control characters.
- **View › Show** switches line numbers, the page guide, the minimap, the notes column, hints and parameter names.
- **View › Zoom** (`Ctrl++`, `Ctrl+-`, `Ctrl+0`) and **Full Screen** (`F11`).
- **View › Tool Windows** holds every panel: outline, folder tree, errors, log filter, data inspector, strings, disassembly, calculator, archive contents ... They are hidden until you want them.

## Web pages and files from the Internet

**File › Open Address** opens a web address (`https://...`): w+ downloads the file and opens it read-only, for example to read the source of a web page, a JSON answer or a script. In a document, `Ctrl+Shift+Click` on a web link does the same, while `Ctrl+Click` opens the link in the browser. Relative links in a downloaded page lead to the same server. In [offline mode](online-and-offline.md) nothing is downloaded.

## Files on FTP and SFTP servers

**File › Open Address** also opens files on servers: `ftp://server/path/file`, `ftps://server/path/file` (FTP with TLS) and `sftp://user@server/path/file` (over SSH). w+ downloads the file into a temporary copy and opens it; **saving uploads it again**. Tab and title bar show the server address, and the tab comes back with the next session. `Ctrl+Shift+Click` on such a link in a document opens it the same way.

- **Passwords** are asked when needed and kept only until w+ ends, never written to disk. Without a user name, FTP logs in anonymously. A wrong password is asked again.
- **Write rights:** when an FTP server says the file may not be written, the file opens read-only. If an upload fails (rights changed, connection lost), the document stays unsaved, so nothing is lost; save again or with **Save As** to a local file.
- **FTP paths** are relative to the folder you land in after logging in, like curl: `ftp://server/docs/a.txt` is `docs/a.txt` there; `ftp://server/%2Fetc/a.conf` is the absolute path `/etc/a.conf`. **SFTP paths** are absolute; `sftp://server/~/notes.md` is in your home folder.
- **SFTP** uses the `sftp` program of OpenSSH, with your SSH keys, `~/.ssh/config` and known hosts. On Windows it is the optional feature "OpenSSH Client". Questions of ssh (an unknown host key, a password, the passphrase of a key) appear in w+'s own dialogs.
- **FTPS:** a certificate w+ does not trust is shown with its fingerprint; you decide whether to connect. Plain `ftp://` sends the password unencrypted: prefer `sftp://` or `ftps://`.
