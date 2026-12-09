"""Builds the icon themes in resources/icons from the original icon packs.

Each theme is a freedesktop icon theme (index.theme + <size>/actions/<name>.png),
so the application only asks for standard names such as "document-new" and
the user can switch themes. Only the icons listed in MAPPINGS are copied.

Usage:
    python -I tools/icons/build_icon_themes.py --fugue <fugue-icons-3.5.6> --tango <tango-icon-theme-0.8.90>

Sources:
    Fugue Icons 3.5.6 (CC BY 3.0, Yusuke Kamiyamane). The original site is offline;
        mirror used: https://github.com/nodiscc/fugue-icons
    Tango Icon Theme 0.8.90 (Public Domain):
        http://tango.freedesktop.org/releases/tango-icon-theme-0.8.90.tar.bz2
"""

import argparse
import pathlib
import shutil
import struct
import zlib

# freedesktop name -> file name in the pack. None: the pack has no matching icon.
# A tuple (base, badge) composes a new icon: `badge` at half size in the
# bottom-left corner of `base`. Tango 0.8.90 has no zoom icons, so they are
# made from its public-domain system-search, list-add and list-remove icons.
MAPPINGS = {
    "fugue": {
        "document-new": "document--plus",
        "document-open": "folder-open-document",
        "document-save": "disk",
        "document-save-as": "disk--pencil",
        "document-print": "printer",
        "window-close": "cross-button",
        "application-exit": "door-open-out",
        "edit-undo": "arrow-curve-180-left",
        "edit-redo": "arrow-curve",
        "edit-cut": "scissors",
        "edit-copy": "document-copy",
        "edit-paste": "clipboard-paste",
        "edit-select-all": "selection-select",
        "edit-find": "binocular",
        "edit-find-replace": "edit-replace",
        "zoom-in": "magnifier-zoom-in",
        "zoom-out": "magnifier-zoom-out",
        "zoom-original": "magnifier-zoom-actual",
        "format-text-bold": "edit-bold",
        "format-text-italic": "edit-italic",
        "format-text-underline": "edit-underline",
        "format-text-strikethrough": "edit-strike",
        "bookmark-new": "bookmark",
        "view-whitespace": "edit-space",
        "view-line-endings": "edit-pilcrow",
    },
    "tango": {
        "document-new": "document-new",
        "document-open": "document-open",
        "document-save": "document-save",
        "document-save-as": "document-save-as",
        "document-print": "document-print",
        "window-close": "process-stop",
        "application-exit": "system-log-out",
        "edit-undo": "edit-undo",
        "edit-redo": "edit-redo",
        "edit-cut": "edit-cut",
        "edit-copy": "edit-copy",
        "edit-paste": "edit-paste",
        "edit-select-all": "edit-select-all",
        "edit-find": "edit-find",
        "edit-find-replace": "edit-find-replace",
        "zoom-in": ("system-search", "list-add"),
        "zoom-out": ("system-search", "list-remove"),
        "zoom-original": "system-search",
        "format-text-bold": "format-text-bold",
        "format-text-italic": "format-text-italic",
        "format-text-underline": "format-text-underline",
        "format-text-strikethrough": "format-text-strikethrough",
        "bookmark-new": "bookmark-new",
        "view-whitespace": None,
        "view-line-endings": None,
    },
}

THEMES = {
    "fugue": {
        "title": "Fugue",
        "comment": "Fugue Icons 3.5.6 by Yusuke Kamiyamane, CC BY 3.0",
        "sizes": [16],
        "source": lambda root, size, name: root / "icons" / f"{name}.png",
        "license": ["README.txt"],
    },
    "tango": {
        "title": "Tango",
        "comment": "Tango Icon Theme 0.8.90, Public Domain",
        "sizes": [16, 32],
        "source": lambda root, size, name: root / f"{size}x{size}" / "actions" / f"{name}.png",
        "license": ["COPYING", "AUTHORS"],
    },
}


# --- minimal PNG support (8-bit RGBA, non-interlaced), so no imaging library is needed


def read_png(path):
    data = path.read_bytes()
    width, height, depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", data[16:29])
    if (depth, color_type, interlace) != (8, 6, 0):
        raise SystemExit(f"{path}: only 8-bit RGBA, non-interlaced PNGs are supported")
    idat = b""
    position = 8
    while position < len(data):
        length, kind = struct.unpack(">I4s", data[position:position + 8])
        if kind == b"IDAT":
            idat += data[position + 8:position + 8 + length]
        position += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 4
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind = raw[start]
        row = bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride):
            left = row[i - 4] if i >= 4 else 0
            up = previous[i]
            up_left = previous[i - 4] if i >= 4 else 0
            if kind == 1:
                row[i] = (row[i] + left) & 0xFF
            elif kind == 2:
                row[i] = (row[i] + up) & 0xFF
            elif kind == 3:
                row[i] = (row[i] + (left + up) // 2) & 0xFF
            elif kind == 4:
                p = left + up - up_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - up_left)
                predictor = left if pa <= pb and pa <= pc else (up if pb <= pc else up_left)
                row[i] = (row[i] + predictor) & 0xFF
        rows.append(row)
        previous = row
    return width, height, rows


def write_png(path, width, height, rows):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))

    raw = b"".join(b"\x00" + bytes(row) for row in rows)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9))
                     + chunk(b"IEND", b""))


def half_size(width, height, rows):
    """2x2 box filter with premultiplied alpha."""
    result = []
    for y in range(0, height, 2):
        row = bytearray()
        for x in range(0, width, 2):
            pixels = [rows[y + dy][(x + dx) * 4:(x + dx) * 4 + 4] for dy in (0, 1) for dx in (0, 1)]
            alpha = sum(p[3] for p in pixels)
            if alpha == 0:
                row += b"\x00\x00\x00\x00"
                continue
            row += bytes(round(sum(p[c] * p[3] for p in pixels) / alpha) for c in range(3))
            row.append(round(alpha / 4))
        result.append(row)
    return width // 2, height // 2, result


def compose(base, badge):
    """Draws `badge` at half size over the bottom-left corner of `base` (source-over)."""
    width, height, rows = base
    badge_width, badge_height, badge_rows = half_size(*badge)
    rows = [bytearray(row) for row in rows]
    top = height - badge_height
    for y in range(badge_height):
        for x in range(badge_width):
            src = badge_rows[y][x * 4:x * 4 + 4]
            dst = rows[top + y][x * 4:x * 4 + 4]
            sa, da = src[3] / 255, dst[3] / 255
            out_alpha = sa + da * (1 - sa)
            if out_alpha == 0:
                continue
            color = [round((src[c] * sa + dst[c] * da * (1 - sa)) / out_alpha) for c in range(3)]
            rows[top + y][x * 4:x * 4 + 4] = bytes(color + [round(out_alpha * 255)])
    return width, height, rows


def build_theme(key, root, output):
    theme = THEMES[key]
    target = output / key
    if target.exists():
        shutil.rmtree(target)
    directories = []
    for size in theme["sizes"]:
        directory = f"{size}x{size}/actions"
        directories.append((directory, size))
        (target / directory).mkdir(parents=True)
        for name, source_name in MAPPINGS[key].items():
            if source_name is None:
                continue
            destination = target / directory / f"{name}.png"
            if isinstance(source_name, tuple):
                # At 16 px a halved 16 px badge is too small to read; halve the 22 px one instead.
                badge_size = 22 if size == 16 else size
                base = theme["source"](root, size, source_name[0])
                badge = theme["source"](root, badge_size, source_name[1])
                write_png(destination, *compose(read_png(base), read_png(badge)))
                continue
            source = theme["source"](root, size, source_name)
            if not source.is_file():
                raise SystemExit(f"{key}: missing {source}")
            shutil.copyfile(source, destination)
    for license_file in theme["license"]:
        shutil.copyfile(root / license_file, target / license_file)

    lines = [
        "[Icon Theme]",
        f"Name={theme['title']}",
        f"Comment={theme['comment']}",
        "Directories=" + ",".join(d for d, _ in directories),
        "",
    ]
    for directory, size in directories:
        lines += [f"[{directory}]", f"Size={size}", "Type=Fixed", ""]
    (target / "index.theme").write_text("\n".join(lines), encoding="utf-8")
    print(f"{key}: {sum(1 for v in MAPPINGS[key].values() if v)} icons x {len(directories)} sizes")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--fugue", type=pathlib.Path, required=True)
    parser.add_argument("--tango", type=pathlib.Path, required=True)
    args = parser.parse_args()
    output = pathlib.Path(__file__).resolve().parents[2] / "resources" / "icons"
    build_theme("fugue", args.fugue, output)
    build_theme("tango", args.tango, output)


if __name__ == "__main__":
    main()
