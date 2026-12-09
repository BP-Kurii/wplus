# Markdown

w+ shows Markdown rendered while you edit it as text: headings are large and without their `#`,
emphasis is drawn as bold or italic, links are underlined, images are shown in the text, and task
lists get real check boxes. The line with the cursor shows its markup, so nothing is hidden while
you type.

![A Markdown file in w+](images/markdown.png)

## What is rendered

- Headings, bold, italic, strikethrough, inline code and keys (`<kbd>`)
- Bulleted, numbered and task lists (click a check box to tick it)
- Tables with aligned columns, quotes and the alert quotes of GitHub (`> [!NOTE]`, `TIP`,
  `IMPORTANT`, `WARNING`, `CAUTION`)
- Fenced code blocks with the colors of their language (` ```json `, ` ```bash ` ...)
- Images, also resized, and links: `Ctrl+Click` opens them; links to headings and footnotes jump
  inside the document
- A table of contents (`[TOC]`), `<details>` blocks, emoji shortcodes such as `:rocket:`

Open [the demo](../assets-test/markdown-demo/demo.md) to see all of it in one file.

## Writing

The **Format** toolbar and menu change the selection or the current line: bold (`Ctrl+B`), italic
(`Ctrl+I`), inline code (`Ctrl+E`), link (`Ctrl+K`), headings 1-3 (`Ctrl+1` to `Ctrl+3`), lists,
quotes and alerts, code blocks, images and tables. The buttons show the formatting at the cursor.

**Format › Table** inserts a table, or turns the selected lines into one (by a separator, or by a
pattern you give). Columns are kept aligned while you type.

## Printing and export

**File › Print Preview** and **Export as PDF** print the rendered view. **File › Export as HTML**
writes a web page of the document: headings, tables, alerts, code blocks and images as in the
view, heading anchors named as on GitHub.
