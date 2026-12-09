"""The program icon of w+ (resources/app): wplus.ico for the executable and wplus-<size>.png
for windows, dialogs and Linux.

Without arguments it draws the placeholder icon (a blue tile with "w+"). With your own icon:

    python -I tools/icons/make_app_icon.py --png my-256.png --png my-48.png --png my-32.png --png my-16.png

Each PNG is used for its size (read from the file); the .ico gets all of them. Give at least a
256x256 PNG; smaller ones look sharper than what Windows scales down. Rebuild w+ afterwards.
No library is needed (only the Python standard library).
"""
import argparse
import math
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'resources', 'app')
SIZES = [16, 24, 32, 48, 64, 128, 256]


def png_bytes(width, height, rgba):
    raw = b''.join(b'\0' + bytes(rgba[y * width * 4:(y + 1) * width * 4]) for y in range(height))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def png_size(data):
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG file')
    return struct.unpack('>II', data[16:24])


def ico_bytes(pngs):
    """An .ico with PNG images (Windows Vista and later)."""
    pngs = sorted(pngs, key=lambda p: png_size(p)[0])
    header = struct.pack('<HHH', 0, 1, len(pngs))
    offset = 6 + 16 * len(pngs)
    entries = b''
    for data in pngs:
        w, h = png_size(data)
        entries += struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    return header + entries + b''.join(pngs)


# ---------------------------------------------------------------- the placeholder

def segment_distance(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def draw(size):
    """A rounded blue tile with a white "w" and an orange "+", drawn in coordinates 0..1."""
    samples = 4
    rgba = bytearray(size * size * 4)
    w_stroke = [(0.18, 0.30), (0.30, 0.74), (0.43, 0.42), (0.56, 0.74), (0.68, 0.30)]
    for y in range(size):
        for x in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(samples):
                for sx in range(samples):
                    u = (x + (sx + 0.5) / samples) / size
                    v = (y + (sy + 0.5) / samples) / size
                    # rounded square
                    r = 0.18
                    qx = max(abs(u - 0.5) - (0.5 - 0.04 - r), 0.0)
                    qy = max(abs(v - 0.5) - (0.5 - 0.04 - r), 0.0)
                    if math.hypot(qx, qy) > r:
                        continue
                    # background: blue, a little lighter at the top
                    color = (37 + int(30 * (1 - v)), 99 + int(40 * (1 - v)), 235, 255)
                    # the "w"
                    d = min(segment_distance(u, v, *w_stroke[i], *w_stroke[i + 1]) for i in range(len(w_stroke) - 1))
                    if d < 0.055:
                        color = (255, 255, 255, 255)
                    # the "+"
                    if (abs(u - 0.80) < 0.035 and abs(v - 0.30) < 0.12) or (abs(v - 0.30) < 0.035 and abs(u - 0.80) < 0.12):
                        color = (251, 176, 59, 255)
                    for k in range(4):
                        acc[k] += color[k] * (color[3] / 255.0 if k < 3 else 1)
            n = samples * samples
            alpha = acc[3] / n
            i = (y * size + x) * 4
            if alpha > 0:
                rgba[i:i + 4] = bytes([min(255, int(acc[0] / n * 255 / alpha)), min(255, int(acc[1] / n * 255 / alpha)),
                                       min(255, int(acc[2] / n * 255 / alpha)), int(alpha)])
    return png_bytes(size, size, rgba)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--png', action='append', default=[], help='your own icon as PNG (repeat for several sizes)')
    args = parser.parse_args()
    os.makedirs(OUT, exist_ok=True)
    pngs = {}
    if args.png:
        for path in args.png:
            with open(path, 'rb') as f:
                data = f.read()
            w, h = png_size(data)
            if w != h or w > 256:
                raise SystemExit(f'{path}: {w}x{h}; square images up to 256x256 are needed')
            pngs[w] = data
        if 256 not in pngs:
            print('note: no 256x256 image given; large icons will look blurry')
    else:
        for size in SIZES:
            pngs[size] = draw(size)
    for name in os.listdir(OUT):  # remove the old sizes
        if name.startswith('wplus-') and name.endswith('.png'):
            os.remove(os.path.join(OUT, name))
    for size, data in pngs.items():
        with open(os.path.join(OUT, f'wplus-{size}.png'), 'wb') as f:
            f.write(data)
    with open(os.path.join(OUT, 'wplus.ico'), 'wb') as f:
        f.write(ico_bytes(list(pngs.values())))
    print('written:', ', '.join(f'wplus-{s}.png' for s in sorted(pngs)), 'and wplus.ico in', OUT)


if __name__ == '__main__':
    main()
