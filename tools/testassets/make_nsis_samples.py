"""NSIS installers for tst_archives, made with NSISBI's makensis (never run).

NSISBI is NSIS with 64-bit sizes; its makensis brings stubs for every compressor, solid or not,
ANSI and Unicode. Writes assets-test/archives/nsis/<compressor>[-solid][-ansi].exe and
classic[-ansi].exe (zlib turned into classic NSIS form, 32-bit, by classic()). Run from
the project folder with the path of makensis.exe:

    python -I tools/testassets/make_nsis_samples.py <NSISBI folder>/makensis.exe [compressor ...]

With compressors (zlib, lzma, bzip2, lz4) only their installers are written again. lz4 also
writes lz4-big-solid.exe: one file of 700,000 bytes (text, noise, text) over many LZ4 chunks
that copy from the chunks before (big_content() below; tst_archives builds the same).
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'archives', 'nsis')
SCRIPT = os.path.join(ROOT, 'tools', 'testassets', 'nsis', 'sample.nsi')

FILES = {
    'readme.txt': b'w+ sample installer\r\n',
    'app.ini': b'[app]\r\nname=sample\r\n' * 40,
    'manual.txt': b''.join(b'line %d of the manual, alpha beta gamma\r\n' % i for i in range(400)),
    'settings.json': b'{"theme": "dark"}\n',
}

VARIANTS = [
    ('zlib', False, False),
    ('zlib', True, False),
    ('zlib', False, True),
    ('lzma', False, False),
    ('lzma', True, False),
    ('bzip2', False, False),
    ('bzip2', True, False),
    ('lz4', False, False),
    ('lz4', True, False),
]


def lcg_bytes(seed, size):
    out = bytearray(size)
    state = seed & 0xFFFFFFFF
    for i in range(size):
        state = (state * 1103515245 + 12345) & 0xFFFFFFFF
        out[i] = state >> 16 & 0xFF
    return bytes(out)


def text_of(name, size):
    out = b''
    i = 0
    while len(out) < size:
        out += ('%s %d ' % (name, i)).encode()
        i += 1
    return out[:size]


def big_content():
    return text_of('big', 300000) + lcg_bytes(9, 100000) + text_of('big', 300000)


BIG_SCRIPT = """Unicode true
OutFile lz4-big-solid.exe
SetCompressor /SOLID lz4
Section
SetOutPath $INSTDIR
File big.bin
SectionEnd
"""


def classic(bi):
    """The same installer in classic NSIS form (32-bit lengths, entries of 7 numbers instead of 9).

    NSISBI writes a 36-byte first header, 8-byte block lengths and ExtractFile with a 64-bit data
    offset; classic NSIS 28 bytes, 4-byte lengths, a 32-bit offset. Only for a non-solid zlib
    installer; the program part stays NSISBI's (the file is never run)."""
    at = bi.find(b'\xEF\xBE\xAD\xDENullsoftInst') - 4
    flags, = struct.unpack_from('<I', bi, at)
    total, = struct.unpack_from('<Q', bi, at + 24)
    raw, = struct.unpack_from('<Q', bi, at + 36)
    assert raw >> 63, 'expects a compressed header block'
    length = raw & ((1 << 63) - 1)
    header = zlib.decompressobj(-15).decompress(bi[at + 44:at + 44 + length])
    # The data blocks: "8-byte length, data" -> "4-byte length, data"; old offset -> new.
    data, end = at + 44 + length, at + total
    blocks, moved, pos, new = bytearray(), {}, data, 0
    while pos + 8 <= end:
        size, = struct.unpack_from('<Q', bi, pos)
        n = size & ((1 << 63) - 1)
        if pos + 8 + n > end:
            break
        moved[pos - data] = new
        blocks += struct.pack('<I', (n | (1 << 31)) if size >> 63 else n) + bi[pos + 8:pos + 8 + n]
        new += 4 + n
        pos += 8 + n
    # The header: entries of 36 bytes -> 28, the blocks after them move up.
    table = [list(struct.unpack_from('<II', header, 4 + 8 * i)) for i in range(8)]
    entries_at, count = table[2]
    out = bytearray()
    for i in range(count):
        e = list(struct.unpack_from('<9I', header, entries_at + 36 * i))
        if e[0] == 20:  # ExtractFile: overwrite, name, offset (low, high), time (low, high), error text, ...
            e = [e[0], e[1], e[2], moved[e[3] | (e[4] << 32)], e[5], e[6], e[7]]
        out += struct.pack('<7I', *e[:7])
    shrink = 8 * count
    for block in table:
        if block[0] > entries_at:
            block[0] -= shrink
    head = bytearray(header[:entries_at]) + out + header[entries_at + 36 * count:]
    for i, (offset, number) in enumerate(table):
        struct.pack_into('<II', head, 4 + 8 * i, offset, number)
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    packed = packer.compress(bytes(head)) + packer.flush()
    rest = struct.pack('<I', len(packed) | (1 << 31)) + packed + bytes(blocks)
    first = struct.pack('<II', flags, 0xDEADBEEF) + b'NullsoftInst' + struct.pack('<II', len(head), 28 + len(rest))
    return bi[:at] + first + rest


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    makensis = sys.argv[1]
    only = set(sys.argv[2:])
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        os.makedirs(os.path.join(work, 'files'))
        for name, data in FILES.items():
            with open(os.path.join(work, 'files', name), 'wb') as f:
                f.write(data)
        # With a BOM: makensis reads a script without one in the system's ANSI code page.
        with open(SCRIPT, 'rb') as f:
            script = f.read()
        with open(os.path.join(work, 'sample.nsi'), 'wb') as f:
            f.write(script if script.startswith(b'\xEF\xBB\xBF') else b'\xEF\xBB\xBF' + script)
        for compressor, solid, ansi in VARIANTS:
            if only and compressor not in only:
                continue
            name = compressor + ('-solid' if solid else '') + ('-ansi' if ansi else '') + '.exe'
            # Solid needs one file ("aio"); "auto" ignores /SOLID.
            args = [makensis, '/V2', '/DOUT=' + name] + (['/XOutFileMode aio'] if solid else []) + ['/X' + ('SetCompressor /SOLID ' if solid else 'SetCompressor ') + compressor]
            if ansi:
                args.append('/DUNICODE_OFF')
            subprocess.run(args + ['sample.nsi'], cwd=work, check=True)
            shutil.copy(os.path.join(work, name), os.path.join(OUT, name))
            print('written', name)
        if not only or 'lz4' in only:
            with open(os.path.join(work, 'big.bin'), 'wb') as f:
                f.write(big_content())
            with open(os.path.join(work, 'big.nsi'), 'wb') as f:
                f.write(b'\xEF\xBB\xBF' + BIG_SCRIPT.encode())
            subprocess.run([makensis, '/V2', '/XOutFileMode aio', 'big.nsi'], cwd=work, check=True)
            shutil.copy(os.path.join(work, 'lz4-big-solid.exe'), os.path.join(OUT, 'lz4-big-solid.exe'))
            print('written lz4-big-solid.exe')
    for source, target in [('zlib-ansi.exe', 'classic-ansi.exe'), ('zlib.exe', 'classic.exe')]:
        if only and 'zlib' not in only:
            break
        with open(os.path.join(OUT, source), 'rb') as f:
            bi = f.read()
        with open(os.path.join(OUT, target), 'wb') as f:
            f.write(classic(bi))
        print('written', target)


main()
