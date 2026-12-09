"""The Markdown demo (assets-test/markdown-demo): demo.md with every element the rendered view
shows, and demo.png, a picture drawn here (a landscape: sky, sun, hills, a lake), so no image
from elsewhere is needed. Only the Python standard library is used.

    python -I tools/testassets/make_markdown_demo.py
"""
import math
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'markdown-demo')


def png(width, height, pixel):
    rows = []
    for y in range(height):
        row = bytearray(b'\0')
        for x in range(width):
            row += bytes(pixel(x / width, y / height))
        rows.append(bytes(row))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b''))


def mix(a, b, t):
    t = max(0.0, min(1.0, t))
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def landscape(u, v):
    horizon = 0.62
    # the lake: the sky mirrored, darker, with ripples
    if v > horizon + 0.02 * math.sin(u * 9):
        depth = (v - horizon) / (1 - horizon)
        water = mix((70, 140, 200), (20, 60, 110), depth)
        ripple = 0.5 + 0.5 * math.sin(v * 220 + math.sin(u * 30) * 3)
        return mix(water, (230, 240, 255), 0.12 * ripple * (1 - depth))
    # hills: two layers of sines
    hill1 = 0.48 + 0.06 * math.sin(u * 7.0 + 1.0) + 0.03 * math.sin(u * 17.0)
    hill2 = 0.55 + 0.04 * math.sin(u * 5.0 + 2.5) + 0.02 * math.sin(u * 23.0)
    if v > hill2:
        return mix((70, 130, 60), (40, 90, 40), (v - hill2) / 0.1)
    if v > hill1:
        return mix((110, 160, 120), (80, 130, 90), (v - hill1) / 0.1)
    # the sun with a glow
    d = math.hypot(u - 0.72, (v - 0.25) * 0.75)
    sky = mix((255, 200, 140), (90, 150, 230), v / horizon * 1.4)
    if d < 0.07:
        return (255, 245, 200)
    return mix((255, 230, 170), sky, (d - 0.07) / 0.18) if d < 0.25 else sky


DEMO = """# w+ Markdown demo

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
"""


def main():
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, 'demo.png'), 'wb') as f:
        f.write(png(480, 270, landscape))
    with open(os.path.join(OUT, 'demo.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(DEMO)
    print('written: demo.md, demo.png in', OUT)


if __name__ == '__main__':
    main()
