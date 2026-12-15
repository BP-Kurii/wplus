[w+ manual](README.md) › [Areas of use](use-cases.md) › Presenting and sharing the screen

# Presenting and sharing the screen

Showing a file in a meeting, a training or a video: the audience should be able to read it, see where you are, and never see a password.

## Make it readable

- **View › Zoom** (`Ctrl++`, `Ctrl+-`, `Ctrl+0`) or `Ctrl` + mouse wheel enlarges the text.
- **View › Full Screen** (`F11`) hides everything but the document.
- **View › Reading View** (`Ctrl+Alt+R`) shows Markdown and data without markup and without a cursor; a plain click follows links, the arrow keys and `Space` scroll like a browser. Line numbers can be hidden (**View › Show › Line Numbers in the Reading View**).
- A dark or light theme (Preferences › Appearance) fits the projector; your own theme can make everything larger and more colorful.
- Minified JSON or XML is shown indented with **View › Formatted View**.

## Point at things

- **Highlights** (`Alt+1` to `Alt+5`) color the passage you are talking about, in five colors; **Highlight All Occurrences** marks every place of a word.
- **Markers** (`Ctrl+Alt+K`) set colored marks with a text, also printed.
- **Notes** (`Ctrl+Alt+M`) put your speaker notes beside the text, never into the file.
- **Bookmarks** (`Ctrl+F2`, then `F2`) jump through the places of your talk in order.
- From a script or an AI tool, `wplus point --lines 10-14 --note "this one"` frames a range with a note ([Command line](command-line.md)).

## Hide what must not be seen

- The **BadWord Filter** hides words of your list (passwords, customer names, swear words) on screen: censored with `*` or blacked out. Hold `F12` to see the real text for a moment. The file is not changed. Set the list in Preferences › Plugins › BadWord Filter.
- Text and screenshots that leave w+ through the command line have passwords and keys replaced by placeholders.

## Showing the difference

**File › Compare With** puts two versions side by side with the changed words highlighted; good for "before and after" ([Comparing files](compare.md)). **File › Export as HTML** or **PDF** gives the audience a copy.
