"""Quantum CAB samples for tst_archives: CAB files with Quantum compression (method 2).

    python -I tools/testassets/make_quantum_samples.py [path to 7z]

No program of today writes Quantum, so the small compressor below does (arithmetic coder, the
seven selectors, the self-sorting models, greedy matches). 7-Zip, which reads Quantum, checks
every cabinet: it must unpack the same bytes (`7z x -so`), so the samples are not only our own
idea of the format.

Writes into assets-test/archives/quantum/:
- text.txt, binary.bin: the content (about 120 KB of text, 90 KB of content.bin)
- text-w21.cab: window 2 MB (42 position slots), several blocks
- text-w10.cab: window 1 KB (20 slots; matches only reach 1 KB back, frames are 32 KB)
- two-files-w16.cab: text.txt and binary.bin in one folder (the models and window carry on)
- binary-w15.cab: binary data, window 32 KB
"""

import os
import pathlib
import random
import shutil
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
ARCHIVES = ROOT / "assets-test" / "archives"
OUT = ARCHIVES / "quantum"

POSITION_BASE = [0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
                 3072, 4096, 6144, 8192, 12288, 16384, 24576, 32768, 49152, 65536, 98304, 131072, 196608, 262144,
                 393216, 524288, 786432, 1048576, 1572864]
POSITION_EXTRA = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
                  14, 14, 15, 15, 16, 16, 17, 17, 18, 18, 19, 19]
LENGTH_BASE = [0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 18, 22, 26, 30, 38, 46, 54, 62, 78, 94, 110, 126, 158, 190, 222, 254]
LENGTH_EXTRA = [0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0]
FRAME = 32768


class Model:
    def __init__(self, start, count):
        self.shifts_left = 4
        self.entries = count
        self.sym = [start + i for i in range(count + 1)]
        self.cum = [count - i for i in range(count + 1)]

    def update(self):
        n = self.entries
        self.shifts_left -= 1
        if self.shifts_left:
            for i in range(n - 1, -1, -1):
                self.cum[i] >>= 1
                if self.cum[i] <= self.cum[i + 1]:
                    self.cum[i] = self.cum[i + 1] + 1
            return
        self.shifts_left = 50
        for i in range(n):
            self.cum[i] = ((self.cum[i] - self.cum[i + 1]) + 1) >> 1
        for i in range(n - 1):  # selection sort, as the format does it
            for j in range(i + 1, n):
                if self.cum[i] < self.cum[j]:
                    self.cum[i], self.cum[j] = self.cum[j], self.cum[i]
                    self.sym[i], self.sym[j] = self.sym[j], self.sym[i]
        for i in range(n - 1, -1, -1):
            self.cum[i] += self.cum[i + 1]


class Frame:
    """One frame: arithmetic bits and raw bits in the order the decoder reads them."""

    def __init__(self):
        self.low, self.high, self.pending = 0, 0xFFFF, 0
        self.arith = []   # arithmetic bits, one per shift (and the flush)
        self.events = []  # None: a shift reads the next arithmetic bit; list: raw bits

    def emit(self, bit):
        self.arith.append(bit)
        self.arith.extend([1 - bit] * self.pending)
        self.pending = 0

    def symbol(self, model, value):
        k = model.sym.index(value, 0, model.entries)
        total = model.cum[0]
        span = self.high - self.low + 1
        self.high = self.low + (model.cum[k] * span) // total - 1
        self.low = self.low + (model.cum[k + 1] * span) // total
        for i in range(k + 1):
            model.cum[i] += 8
        if model.cum[0] > 3800:
            model.update()
        while True:
            if self.high < 0x8000:
                self.emit(0)
            elif self.low >= 0x8000:
                self.emit(1)
                self.low -= 0x8000
                self.high -= 0x8000
            elif self.low >= 0x4000 and self.high < 0xC000:
                self.pending += 1
                self.low -= 0x4000
                self.high -= 0x4000
            else:
                break
            self.low = 2 * self.low
            self.high = 2 * self.high + 1
            self.events.append(None)

    def raw(self, value, n):
        if n:
            self.events.append([(value >> (n - 1 - i)) & 1 for i in range(n)])

    def finish(self):
        self.pending += 1
        self.emit(0 if self.low < 0x4000 else 1)
        arith = self.arith + [0] * (16 + len(self.events) + 16)
        bits = arith[:16]
        shift = 16
        for event in self.events:
            if event is None:
                bits.append(arith[shift])
                shift += 1
            else:
                bits.extend(event)
        bits.extend(arith[shift:shift + 2])  # 7-Zip reads two more bits, then the block must end
        bits.extend([0] * (-len(bits) % 8))
        return bytes(int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))


def slot(value, bases, extras, count):
    for s in range(count - 1, -1, -1):
        if bases[s] <= value and value - bases[s] < (1 << extras[s]) or (bases[s] == value):
            return s
    return None


def compress(data, window_bits):
    window = 1 << window_bits
    slots = 2 * window_bits
    literals = [Model(64 * i, 64) for i in range(4)]
    position3, position4, position = Model(0, min(slots, 24)), Model(0, min(slots, 36)), Model(0, slots)
    lengths, selector = Model(0, 27), Model(0, 7)
    table = {}
    blocks = []
    for frame_start in range(0, len(data), FRAME):
        frame_end = min(frame_start + FRAME, len(data))
        f = Frame()
        i = frame_start
        while i < frame_end:
            best_len, best_off = 0, 0
            key = data[i:i + 3]
            for candidate in table.get(key, [])[-8:]:
                off = i - candidate
                if off > window:
                    continue
                n = 0
                while i + n < frame_end and n < 259 and data[candidate + n] == data[i + n]:
                    n += 1
                if n > best_len:
                    best_len, best_off = n, off
            table.setdefault(key, []).append(i)
            choice = None
            if best_len >= 5:
                s = slot(best_off - 1, POSITION_BASE, POSITION_EXTRA, slots)
                if s is not None:
                    choice = (6, best_len, s)
            if choice is None and best_len >= 4:
                s = slot(best_off - 1, POSITION_BASE, POSITION_EXTRA, min(slots, 36))
                if s is not None:
                    choice = (5, 4, s)
            if choice is None and best_len >= 3:
                s = slot(best_off - 1, POSITION_BASE, POSITION_EXTRA, min(slots, 24))
                if s is not None:
                    choice = (4, 3, s)
            if choice is None:
                byte = data[i]
                f.symbol(selector, byte >> 6)
                f.symbol(literals[byte >> 6], byte)
                i += 1
                continue
            kind, length, s = choice
            f.symbol(selector, kind)
            if kind == 6:
                ls = slot(length - 5, LENGTH_BASE, LENGTH_EXTRA, 27)
                f.symbol(lengths, ls)
                f.raw(length - 5 - LENGTH_BASE[ls], LENGTH_EXTRA[ls])
            f.symbol({4: position3, 5: position4, 6: position}[kind], s)
            f.raw(best_off - 1 - POSITION_BASE[s], POSITION_EXTRA[s])
            for k in range(1, length):
                if i + k + 3 <= len(data):
                    table.setdefault(data[i + k:i + k + 3], []).append(i + k)
            i += length
        blocks.append((f.finish(), frame_end - frame_start))
    return blocks


def cabinet(files, window_bits):
    """One folder with Quantum (level 4, the window's bits) holding `files` [(name, content)]."""
    content = b"".join(data for _, data in files)
    blocks = compress(content, window_bits)
    entries = b""
    offset = 0
    for name, data in files:
        entries += struct.pack("<IIHHHH", len(data), offset, 0, 0x5A6F, 0, 0x20) + name.encode() + b"\0"
        offset += len(data)
    files_at = 36 + 8
    data_at = files_at + len(entries)
    body = b"".join(struct.pack("<IHH", 0, len(packed), size) + packed for packed, size in blocks)
    total = data_at + len(body)
    header = b"MSCF" + struct.pack("<IIIII", 0, total, 0, files_at, 0) + bytes([3, 1]) \
        + struct.pack("<HHHHH", 1, len(files), 0, 0, 0)
    folder = struct.pack("<IHH", data_at, len(blocks), 2 | (4 << 4) | (window_bits << 8))
    return header + folder + entries + body


def main():
    seven = sys.argv[1] if len(sys.argv) > 1 else (shutil.which("7z") or shutil.which("7zz"))
    if not seven:
        raise SystemExit("7z not found; pass its path")
    OUT.mkdir(parents=True, exist_ok=True)
    rng = random.Random(2)
    words = ("quantum window frame model symbol selector match literal arithmetic coder cabinet folder block "
             "the of and to in is that for it as with be by on not this are or from at which").split()
    text = "".join(" ".join(rng.choice(words) for _ in range(rng.randrange(3, 14))) + rng.choice([".\n", ", ", "; "])
                   for _ in range(9000)).encode()[:120000]
    binary = (ARCHIVES / "content.bin").read_bytes()[100000:190000]
    (OUT / "text.txt").write_bytes(text)
    (OUT / "binary.bin").write_bytes(binary)

    samples = {
        "text-w21.cab": ([("text.txt", text)], 21),
        "text-w10.cab": ([("text.txt", text)], 10),
        "two-files-w16.cab": ([("text.txt", text), ("binary.bin", binary)], 16),
        "binary-w15.cab": ([("binary.bin", binary)], 15),
    }
    for name, (files, bits) in samples.items():
        (OUT / name).write_bytes(cabinet(files, bits))
        for inner, data in files:
            got = subprocess.run([seven, "x", "-so", str(OUT / name), inner], stdout=subprocess.PIPE,
                                 stderr=subprocess.DEVNULL, check=True).stdout
            if got != data:
                raise SystemExit("%s: 7-Zip reads other bytes for %s" % (name, inner))
        print(name, os.path.getsize(OUT / name))


if __name__ == "__main__":
    main()
