# w+ Markdown demo

This document shows what the **rendered view** of w+ draws. Put the cursor on a line to
see its *markup*; everything else stays rendered. Print it (File > Print Preview) to see
the same on paper.

[[TOC]]

## Text

Text can be **bold**, *italic*, ***both***, ~~struck through~~ or `code`. Links open with
Ctrl+Click: [w+ on the web](https://example.org/wplus) or an address like
https://example.org/docs. A footnote[^1] jumps to its text with Ctrl+Click. Emoji
shortcodes become pictures :tada: :rocket: :+1:, keys look like <kbd>Ctrl</kbd>+<kbd>S</kbd>,
and a line can break<br>inside a paragraph. <!-- This comment is hidden. -->

### Lists

- Bullet points
- with a second level:
  - nested item
  - another one
- and back

1. Numbered
2. lists
3. count on

### Tasks

- [x] Write the demo
- [x] Draw a picture
- [ ] Print it

## A table

| Format   | Extension     | Highlighting | Structure |
|:---------|:-------------:|-------------:|-----------|
| JSON     | `.json`       |          yes | tree      |
| YAML     | `.yaml`, `.yml` |        yes | tree      |
| Markdown | `.md`         |          yes | headings  |
| INI      | `.ini`        |          yes | sections  |

## A quote

> w+ is deliberately smaller and clearer than an IDE: an editor that starts fast
> and makes reading and editing these files easy.

> [!NOTE]
> Alerts are quotes in color: NOTE, TIP, IMPORTANT, WARNING and CAUTION.

> [!WARNING]
> Large files open read-only until they are indexed.

## Code

```json
{
  "name": "w+",
  "fast": true,
  "formats": ["json", "yaml", "markdown"]
}
```

```bash
for file in *.md; do
  echo "$file"
done
```

## A picture

![A landscape drawn for this demo](demo.png){width=480}

---

*The end of the demo.*

[^1]: Footnotes collect their text at the end of the document.
