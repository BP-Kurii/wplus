"""LZ4 frame samples for tst_archives: .lz4 files.

    python -I tools/testassets/make_lz4_samples.py [path to zstd]

The reference files come from the zstd program, which writes the LZ4 frame format through liblz4
(`zstd --format=lz4`: linked 64 KB blocks with the content checksum); zstd also tests every file
(`zstd -t`). The variants liblz4 offers only through the lz4 program (content size, block checksums,
independent and stored blocks, 4 MB blocks, the legacy format, skippable frames) are written by
the small greedy LZ4 compressor below; zstd reads those too, except the legacy file, which a
small decoder below checks.

Writes into assets-test/archives/lz4/, from content.bin and bundle.tar of make_archive_samples.py:
- content.bin.lz4: zstd -9 (liblz4 HC), linked blocks, content checksum
- content-fast.bin.lz4: zstd -1 (liblz4 fast)
- bundle.tar.lz4: the TAR, so the files inside are listed
- empty.lz4: zstd, no content
- content-own.bin.lz4: own compressor, 64 KB independent blocks, content size, block checksums
- content-linked.bin.lz4: own, 64 KB linked blocks (matches into the block before), no checksums
- content-big.bin.lz4: own, 4 MB blocks, content size, content checksum
- content-frames.bin.lz4: a skippable frame, two frames (halves), a stored block in the second
- content-legacy.bin.lz4: the legacy format (magic 0x184C2102, 8 MB blocks)
- random.bin.lz4: incompressible bytes (stored blocks) and random.bin itself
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
OUT = ARCHIVES / "lz4"

P1, P2, P3, P4, P5 = 2654435761, 2246822519, 3266489917, 668265263, 374761393
M32 = 0xFFFFFFFF


def rotl(x, r):
    return ((x << r) | (x >> (32 - r))) & M32


def xxh32(data, seed=0):
    n = len(data)
    i = 0
    if n >= 16:
        v = [(seed + P1 + P2) & M32, (seed + P2) & M32, seed, (seed - P1) & M32]
        while i + 16 <= n:
            for k in range(4):
                lane = struct.unpack_from("<I", data, i + 4 * k)[0]
                v[k] = (rotl((v[k] + lane * P2) & M32, 13) * P1) & M32
            i += 16
        h = (rotl(v[0], 1) + rotl(v[1], 7) + rotl(v[2], 12) + rotl(v[3], 18)) & M32
    else:
        h = (seed + P5) & M32
    h = (h + n) & M32
    while i + 4 <= n:
        h = (rotl((h + struct.unpack_from("<I", data, i)[0] * P3) & M32, 17) * P4) & M32
        i += 4
    while i < n:
        h = (rotl((h + data[i] * P5) & M32, 11) * P1) & M32
        i += 1
    h ^= h >> 15
    h = (h * P2) & M32
    h ^= h >> 13
    h = (h * P3) & M32
    h ^= h >> 16
    return h


def length_bytes(value):
    out = bytearray()
    while value >= 255:
        out.append(255)
        value -= 255
    out.append(value)
    return out


def compress_block(history, block):
    """A raw LZ4 block of `block`; matches may reach into `history` (at most 64 KB before)."""
    data = history + block
    start = len(history)
    out = bytearray()
    table = {}
    for p in range(max(0, start - 65535), start):  # the history's positions
        if p + 4 <= len(data):
            table[data[p:p + 4]] = p
    anchor = start
    i = start
    limit = len(data) - 12  # the last 5 bytes are literals, the last match starts 12 bytes before the end
    while i < limit:
        key = data[i:i + 4]
        candidate = table.get(key)
        table[key] = i
        if candidate is None or i - candidate > 65535:
            i += 1
            continue
        length = 4
        while i + length < len(data) - 5 and data[candidate + length] == data[i + length]:
            length += 1
        literals = data[anchor:i]
        token = (min(len(literals), 15) << 4) | min(length - 4, 15)
        out.append(token)
        if len(literals) >= 15:
            out += length_bytes(len(literals) - 15)
        out += literals
        out += struct.pack("<H", i - candidate)
        if length - 4 >= 15:
            out += length_bytes(length - 4 - 15)
        i += length
        anchor = i
    literals = data[anchor:]
    out.append(min(len(literals), 15) << 4)
    if len(literals) >= 15:
        out += length_bytes(len(literals) - 15)
    out += literals
    return bytes(out)


def frame(content, block_id=4, independent=True, block_checksum=False, content_size=False,
          content_checksum=False, store_blocks=()):
    flags = 0x40 | (0x20 if independent else 0) | (0x10 if block_checksum else 0) \
        | (0x08 if content_size else 0) | (0x04 if content_checksum else 0)
    descriptor = bytes([flags, block_id << 4])
    if content_size:
        descriptor += struct.pack("<Q", len(content))
    out = bytearray(struct.pack("<I", 0x184D2204) + descriptor + bytes([(xxh32(descriptor) >> 8) & 0xFF]))
    size = 1 << (2 * block_id + 8)
    for n, at in enumerate(range(0, len(content), size)):
        block = content[at:at + size]
        history = b"" if independent else content[max(0, at - 65536):at]
        packed = compress_block(history, block)
        if n in store_blocks or len(packed) >= len(block):
            payload, word = block, len(block) | 0x80000000
        else:
            payload, word = packed, len(packed)
        out += struct.pack("<I", word) + payload
        if block_checksum:
            out += struct.pack("<I", xxh32(payload))
    out += struct.pack("<I", 0)
    if content_checksum:
        out += struct.pack("<I", xxh32(content))
    return bytes(out)


def legacy(content):
    out = bytearray(struct.pack("<I", 0x184C2102))
    for at in range(0, len(content), 8 << 20):
        packed = compress_block(b"", content[at:at + (8 << 20)])
        out += struct.pack("<I", len(packed)) + packed
    return bytes(out)


def decompress_block(packed):
    """A raw LZ4 block back to bytes (checks the legacy file, which zstd does not read)."""
    out = bytearray()
    i = 0

    def length(base):
        nonlocal i
        value = base
        if base == 15:
            while True:
                b = packed[i]
                i += 1
                value += b
                if b != 255:
                    break
        return value

    while i < len(packed):
        token = packed[i]
        i += 1
        n = length(token >> 4)
        out += packed[i:i + n]
        i += n
        if i >= len(packed):
            break
        offset = struct.unpack_from("<H", packed, i)[0]
        i += 2
        for _ in range(length(token & 15) + 4):
            out.append(out[-offset])
    return bytes(out)


def read_legacy(data):
    out = bytearray()
    at = 4
    while at < len(data):
        size = struct.unpack_from("<I", data, at)[0]
        out += decompress_block(data[at + 4:at + 4 + size])
        at += 4 + size
    return bytes(out)


def zstd_lz4(tool, args, path):
    return subprocess.run([tool, "-q", "-c", "--format=lz4", *args, str(path)], stdout=subprocess.PIPE, check=True).stdout


def main():
    tool = sys.argv[1] if len(sys.argv) > 1 else shutil.which("zstd")
    if not tool:
        raise SystemExit("zstd not found; pass its path")
    OUT.mkdir(parents=True, exist_ok=True)
    content_path = ARCHIVES / "content.bin"
    content = content_path.read_bytes()

    (OUT / "content.bin.lz4").write_bytes(zstd_lz4(tool, ["-9"], content_path))
    (OUT / "content-fast.bin.lz4").write_bytes(zstd_lz4(tool, ["-1"], content_path))
    (OUT / "bundle.tar.lz4").write_bytes(zstd_lz4(tool, [], ARCHIVES / "bundle.tar"))
    (OUT / "empty.lz4").write_bytes(subprocess.run([tool, "-q", "-c", "--format=lz4"], input=b"",
                                                   stdout=subprocess.PIPE, check=True).stdout)

    (OUT / "content-own.bin.lz4").write_bytes(frame(content, block_checksum=True, content_size=True))
    (OUT / "content-linked.bin.lz4").write_bytes(frame(content, independent=False))
    (OUT / "content-big.bin.lz4").write_bytes(frame(content, block_id=7, content_size=True, content_checksum=True))
    half = len(content) // 2
    skippable = struct.pack("<II", 0x184D2A53, 5) + b"skip!"
    (OUT / "content-frames.bin.lz4").write_bytes(
        skippable + frame(content[:half], content_checksum=True)
        + frame(content[half:], independent=False, content_size=True, store_blocks=(1,)))
    (OUT / "content-legacy.bin.lz4").write_bytes(legacy(content))

    rng = random.Random(4)
    noise = bytes(rng.randrange(256) for _ in range(100000))
    (OUT / "random.bin").write_bytes(noise)
    (OUT / "random.bin.lz4").write_bytes(frame(noise, content_checksum=True))

    # The reference decoder reads every file back to its content.
    if read_legacy((OUT / "content-legacy.bin.lz4").read_bytes()) != content:
        raise SystemExit("content-legacy.bin.lz4: wrong content")
    for name in sorted(os.listdir(OUT)):
        if name.endswith(".lz4") and name != "content-legacy.bin.lz4":  # zstd reads no legacy frames
            got = subprocess.run([tool, "-q", "-d", "-c", "--format=lz4", str(OUT / name)],
                                 stdout=subprocess.PIPE, check=True).stdout
            expected = {"bundle.tar.lz4": (ARCHIVES / "bundle.tar").read_bytes(), "empty.lz4": b"",
                        "random.bin.lz4": noise}.get(name, content)
            if got != expected:
                raise SystemExit("%s: zstd reads other content" % name)
    print("ok")


if __name__ == "__main__":
    main()
