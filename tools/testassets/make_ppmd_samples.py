"""PPMd samples for tst_archives: 7z archives packed with PPMd (variant H) by 7-Zip.

    python -I tools/testassets/make_ppmd_samples.py [path to 7z]

Writes into assets-test/archives/ppmd/ (one file per archive, so each archive is one PPMd stream):
- text.txt / binary.bin: the content (generated text of about 600 KB, content.bin of
  make_archive_samples.py with some noise)
- text-o6.7z: order 6, 16 MB (the model never fills the memory)
- text-o32-small.7z: order 32, 256 KB (the memory fills again and again: free blocks are glued,
  the model restarts)
- text-o24-1m.7z: order 24, 1 MB (p7zip allows orders up to 32)
- text-o2.7z: order 2, 64 KB
- binary-o8-small.7z: order 8, 128 KB, binary data
- binary-o16.7z: order 16, 8 MB
- zip-o8.zip: ZIP method 98 (PPMd variant I rev. 1), order 8, 16 MB, restore method "restart"
- zip-o16-1m.zip: order 16, 1 MB, restore method "cut off" (p7zip writes it with -mx=9): the
  model is cut off again and again
- zip-o4-1m.zip: order 4, 1 MB, "restart": the model restarts again and again
- zip-binary-o10-1m.zip: binary data, order 10, 1 MB, "cut off"
7-Zip checks every archive (`7z t`).
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
ARCHIVES = ROOT / "assets-test" / "archives"
OUT = ARCHIVES / "ppmd"

WORDS = ("the of and to in is that for it as was with be by on not he this are or his from at which but have an "
         "they you were her she there one all we their been has would when if will more no out do so can what up "
         "said about other into than its time only could new them man some these then two first may any like now "
         "my such make over our even most me state after also made many did must before back see through way "
         "where get much go well your know should down work year because come people just say each those take "
         "editor archive memory context symbol model order frequency escape table node unit block").split()


def text(rng, size):
    out = []
    length = 0
    while length < size:
        sentence = " ".join(rng.choice(WORDS) for _ in range(rng.randrange(4, 18)))
        line = sentence[0].upper() + sentence[1:] + rng.choice([". ", "! ", "? ", ".\n", ",\n", ";\n"])
        if rng.random() < 0.05:
            line += "%d-%04d %s\n" % (rng.randrange(1990, 2030), rng.randrange(10000), "#" * rng.randrange(1, 40))
        out.append(line)
        length += len(line)
    return "".join(out).encode("utf-8")


def pack(seven, name, source, method):
    target = OUT / name
    if target.exists():
        target.unlink()
    subprocess.run([seven, "a", "-t7z", "-m0=" + method, "-mtm=off", "-mtc=off", "-mta=off", "-ms=off",
                    str(target), source.name], cwd=OUT, check=True, stdout=subprocess.DEVNULL)
    subprocess.run([seven, "t", str(target)], check=True, stdout=subprocess.DEVNULL)


def pack_zip(seven, name, source, order, memory, extra=()):
    target = OUT / name
    if target.exists():
        target.unlink()
    subprocess.run([seven, "a", "-tzip", "-mm=PPMd", "-mo=%d" % order, "-mmem=" + memory, *extra, str(target), source.name],
                   cwd=OUT, check=True, stdout=subprocess.DEVNULL)
    subprocess.run([seven, "t", str(target)], check=True, stdout=subprocess.DEVNULL)


def main():
    seven = sys.argv[1] if len(sys.argv) > 1 else (shutil.which("7z") or shutil.which("7zz"))
    if not seven:
        raise SystemExit("7z not found; pass its path")
    OUT.mkdir(parents=True, exist_ok=True)
    rng = random.Random(159)
    (OUT / "text.txt").write_bytes(text(rng, 600 * 1024))
    content = (ARCHIVES / "content.bin").read_bytes()
    noise = bytes(rng.randrange(256) for _ in range(40000))
    (OUT / "binary.bin").write_bytes(content[:150000] + noise + content[150000:])

    pack(seven, "text-o6.7z", OUT / "text.txt", "PPMd:o=6:mem=16m")
    pack(seven, "text-o32-small.7z", OUT / "text.txt", "PPMd:o=32:mem=256k")
    pack(seven, "text-o24-1m.7z", OUT / "text.txt", "PPMd:o=24:mem=1m")
    pack(seven, "text-o2.7z", OUT / "text.txt", "PPMd:o=2:mem=64k")
    pack(seven, "binary-o8-small.7z", OUT / "binary.bin", "PPMd:o=8:mem=128k")
    pack(seven, "binary-o16.7z", OUT / "binary.bin", "PPMd:o=16:mem=8m")
    pack_zip(seven, "zip-o8.zip", OUT / "text.txt", 8, "16m")
    pack_zip(seven, "zip-o16-1m.zip", OUT / "text.txt", 16, "1m", ["-mx=9"])  # -mx=9: restore method "cut off"
    pack_zip(seven, "zip-o4-1m.zip", OUT / "text.txt", 4, "1m")
    pack_zip(seven, "zip-binary-o10-1m.zip", OUT / "binary.bin", 10, "1m", ["-mx=9"])
    for name in sorted(os.listdir(OUT)):
        print(name, os.path.getsize(OUT / name))


if __name__ == "__main__":
    main()
