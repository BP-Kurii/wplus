[w+ manual](README.md) › Markdown

# Markdown

w+ shows Markdown rendered while you edit it as text: headings are large and without their `#`, emphasis is drawn as bold or italic, links are underlined, images are shown in the text, and task lists get real check boxes. The line with the cursor shows its markup, so nothing is hidden while you type. Switched off, **View › Formatted View** (`Ctrl+Shift+M`) shows the raw Markdown.

![A Markdown file in w+](images/markdown.png)

## What is rendered

- Headings, bold, italic, strikethrough, inline code and keys (`<kbd>`)
- Bulleted, numbered and task lists (click a check box to tick it)
- Tables with aligned columns, quotes and the alert quotes of GitHub (`> [!NOTE]`, `TIP`, `IMPORTANT`, `WARNING`, `CAUTION`)
- Fenced code blocks with the colors of their language (` ```json `, ` ```bash ` ...)
- Images, also resized, and links: `Ctrl+Click` opens them; links to headings and footnotes jump inside the document
- A table of contents (`[TOC]`), `<details>` blocks, emoji shortcodes such as `:rocket:`

The demo `assets-test/markdown-demo/demo.md` in w+'s source shows all of it in one file.

## Reading view

**View › Reading View** (`Ctrl+Alt+R`, the same keys switch back) shows the file only for reading: nothing can be typed, there is no cursor, and the markup stays hidden everywhere, also in the line you click. A plain click follows a link (another Markdown file opens in the reading view too, at the heading the link names), a click on a check box still ticks it, and the change can be saved. The arrow keys, `Page Up`/`Page Down`, `Space`, `Home` and `End` scroll like in a browser; text can be selected and copied. Line numbers can be switched off for it with **View › Show › Line Numbers in the Reading View**. JSON, XML, CSV and the other formats show their formatted view the same way.

This manual uses the same view: **Help › User Manual** (`F1`) opens it in a window of its own, with the chapters on the left, a search through all pages (`Ctrl+F`) and Back/Forward (`Alt+Left`/`Alt+Right`); links to other pages open in the same window.

![The manual in its own window: the chapters on the left, a page in the reading view](images/help.png)

## Writing

The **Format** toolbar and menu change the selection or the current line: bold (`Ctrl+B`), italic (`Ctrl+I`), inline code (`Ctrl+E`), link (`Ctrl+K`), headings 1-3 (`Ctrl+1` to `Ctrl+3`), lists, quotes and alerts, code blocks, images and tables. The buttons show the formatting at the cursor.

**Format › Table** inserts a table, or turns the selected lines into one (by a separator, or by a pattern you give). Columns are kept aligned while you type.

## Printing and export

**File › Print Preview** and **Export as PDF** print the rendered view. **File › Export as HTML** writes a web page of the document: headings, tables, alerts, code blocks and images as in the view, heading anchors named as on GitHub.
