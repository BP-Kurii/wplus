"""Zstandard samples for tst_archives: made by the zstd program on PATH.

    python -I tools/testassets/make_zstd_samples.py [path to zstd]

Writes into assets-test/archives/zstd/, from content.bin and bundle.tar of make_archive_samples.py:
- content.bin.zst: level 3 with the checksum (Huffman literals, FSE sequences, repeat offsets)
- content-19.bin.zst: level 19, long matches, no checksum
- content-blocks.bin.zst: 1 KB blocks with the content size (many blocks, tables repeated)
- content-window.bin.zst: a 1 KB window (the decoder drops what is older)
- content-stream.bin.zst: from a pipe (no content size), with a skippable frame before and a
  second frame after (both frames decode to the halves)
- pattern.bin.zst: runs of one byte (RLE blocks and RLE literals)
- random.bin.zst: incompressible bytes (raw blocks) and random.bin itself
- bundle.tar.zst: the TAR, so the files inside are listed
- empty.zst: an empty frame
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
OUT = ARCHIVES / "zstd"


def zstd(tool, args, data):
    result = subprocess.run([tool, "-q", "-c", *args], input=data, stdout=subprocess.PIPE, check=True)
    return result.stdout


def zstd_file(tool, args, path):
    result = subprocess.run([tool, "-q", "-c", *args, str(path)], stdout=subprocess.PIPE, check=True)
    return result.stdout


def main():
    tool = sys.argv[1] if len(sys.argv) > 1 else shutil.which("zstd")
    if not tool:
        raise SystemExit("zstd not found; pass its path")
    OUT.mkdir(parents=True, exist_ok=True)
    content_path = ARCHIVES / "content.bin"
    content = content_path.read_bytes()

    (OUT / "content.bin.zst").write_bytes(zstd_file(tool, ["-3", "--check"], content_path))
    (OUT / "content-19.bin.zst").write_bytes(zstd_file(tool, ["-19", "--no-check"], content_path))
    (OUT / "content-blocks.bin.zst").write_bytes(zstd_file(tool, ["-6", "--check", "-B1024"], content_path))
    (OUT / "content-window.bin.zst").write_bytes(zstd_file(tool, ["-12", "--check", "--zstd=wlog=10"], content_path))

    half = len(content) // 2
    skippable = struct.pack("<II", 0x184D2A5E, 7) + b"skipped"
    first = zstd(tool, ["-5", "--check"], content[:half])  # from a pipe: no content size
    second = zstd(tool, ["-1", "--no-check"], content[half:])
    (OUT / "content-stream.bin.zst").write_bytes(skippable + first + second)

    rng = random.Random(127)
    pattern = b"".join(bytes([rng.randrange(256)]) * rng.randrange(1, 300000) for _ in range(4))
    (OUT / "pattern.bin").write_bytes(pattern)
    (OUT / "pattern.bin.zst").write_bytes(zstd_file(tool, ["--check"], OUT / "pattern.bin"))

    noise = bytes(rng.randrange(256) for _ in range(200000))
    (OUT / "random.bin").write_bytes(noise)
    (OUT / "random.bin.zst").write_bytes(zstd_file(tool, ["--check"], OUT / "random.bin"))

    (OUT / "bundle.tar.zst").write_bytes(zstd_file(tool, ["-9", "--check"], ARCHIVES / "bundle.tar"))
    (OUT / "empty.zst").write_bytes(zstd(tool, ["--check"], b""))

    # The program's own test of every file.
    for name in sorted(os.listdir(OUT)):
        if name.endswith(".zst"):
            subprocess.run([tool, "-q", "-t", str(OUT / name)], check=True)
    print("ok")


if __name__ == "__main__":
    main()
