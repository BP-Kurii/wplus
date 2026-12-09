"""Small archives for tst_archives (the Archive Contents plugin).

Writes assets-test/archives/<name>. Uses Python's own zipfile, tarfile and gzip; the cases those
cannot write (names in code page 437, ZIP64 records, an encrypted entry, a self-extracting
prefix, a damaged checksum) are patched or built by hand. The expected lists are in the test.
RAR and CAB samples come from make_binary_samples.py (assets-test/binary-formats). Run from the
project folder:

    python -I tools/testassets/make_archive_samples.py
"""
import bz2
import gzip
import io
import lzma
import os
import struct
import tarfile
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'archives')
STAMP = (2024, 5, 17, 13, 45, 30)  # local time in ZIP (DOS) fields
UNIX = 1700000000                  # 2023-11-14 22:13:20 UTC


def le32(v): return struct.pack('<I', v)


def write(name, data):
    with open(os.path.join(OUT, name), 'wb') as f:
        f.write(data)


def text(n, seed):
    # Text that compresses well but not trivially (dynamic Huffman blocks).
    words = [b'alpha', b'beta', b'gamma', b'delta', b'epsilon', b'zeta', b'eta', b'theta']
    out = bytearray()
    x = seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out += words[x % len(words)] + (b'\n' if x % 7 == 0 else b' ')
    return bytes(out[:n])


def zip_bytes(entries, comment=b''):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, 'w') as z:
        for name, data, method in entries:
            info = zipfile.ZipInfo(name, STAMP)
            info.compress_type = method
            if name.endswith('/'):
                info.external_attr = 0x10
            z.writestr(info, data)
        z.comment = comment
    return stream.getvalue()


os.makedirs(OUT, exist_ok=True)

# Stored and deflated files, folders (one only implied by a file in it), a UTF-8 name.
mixed = zip_bytes([
    ('readme.txt', b'stored text\n', zipfile.ZIP_STORED),
    ('docs/', b'', zipfile.ZIP_STORED),
    ('docs/manual.txt', text(20000, 1), zipfile.ZIP_DEFLATED),
    ('src/main/app.c', b'int main(void) { return 0; }\n', zipfile.ZIP_DEFLATED),
    ('Größe ä.txt', b'umlaut\n', zipfile.ZIP_DEFLATED),
], b'a comment')
write('mixed.zip', mixed)
# The same content under another name: found by its content, not the extension.
write('savegame.json', zip_bytes([('SaveData.json', b'{"level": 3}\n', zipfile.ZIP_DEFLATED)]))

# A name in code page 437 without the UTF-8 flag: "\x84rger.txt" is "ärger.txt".
legacy = bytearray(zip_bytes([('Xrger.txt', b'cp437\n', zipfile.ZIP_STORED)]))
for at in [i for i in range(len(legacy)) if legacy[i:i + 9] == b'Xrger.txt']:
    legacy[at] = 0x84
write('legacy-cp437.zip', bytes(legacy))

# An entry marked as encrypted (flag bit 0 in the central directory).
encrypted = bytearray(zip_bytes([('secret.txt', b'not really secret\n', zipfile.ZIP_STORED)]))
central = encrypted.index(b'PK\x01\x02')
struct.pack_into('<H', encrypted, central + 8, struct.unpack_from('<H', encrypted, central + 8)[0] | 1)
write('encrypted.zip', bytes(encrypted))

# A self-extracting archive: a program before the ZIP, offsets counted from the ZIP's start.
write('sfx.exe', b'MZ' + b'\0' * 1022 + zip_bytes([('inside.txt', b'sfx\n', zipfile.ZIP_STORED)]))


# ZIP64: sizes and the offset in the extra field, the end records of ZIP64, built by hand.
def zip64():
    name = b'big.bin'
    data = b'zip64 data\n'
    crc = zlib.crc32(data)
    local = struct.pack('<IHHHHHIIIHH', 0x04034B50, 45, 0, 0, 0, 0x5821, crc, 0xFFFFFFFF, 0xFFFFFFFF, len(name), 20)
    local += name + struct.pack('<HHQQ', 1, 16, len(data), len(data)) + data
    extra = struct.pack('<HHQQQ', 1, 24, len(data), len(data), 0)
    cd = struct.pack('<IHHHHHHIIIHHHHHII', 0x02014B50, 45, 45, 0, 0, 0, 0x5821, crc, 0xFFFFFFFF, 0xFFFFFFFF,
                     len(name), len(extra), 0, 0, 0, 0, 0xFFFFFFFF) + name + extra
    cd_offset = len(local)
    eocd64_offset = cd_offset + len(cd)
    eocd64 = struct.pack('<IQHHIIQQQQ', 0x06064B50, 44, 45, 45, 0, 0, 1, 1, len(cd), cd_offset)
    locator = struct.pack('<IIQI', 0x07064B50, 0, eocd64_offset, 1)
    eocd = struct.pack('<IHHHHIIH', 0x06054B50, 0, 0, 0xFFFF, 0xFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0)
    return local + cd + eocd64 + locator + eocd
write('zip64.zip', zip64())


# TAR (PAX: a long path, a symlink, a folder, an umlaut) and the same compressed.
def tar_bytes(fmt=tarfile.PAX_FORMAT):
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode='w', format=fmt) as t:
        def add(name, data=None, kind=tarfile.REGTYPE, link=''):
            info = tarfile.TarInfo(name)
            info.mtime = UNIX
            info.type = kind
            info.linkname = link
            if data is not None:
                info.size = len(data)
            t.addfile(info, io.BytesIO(data) if data is not None else None)
        add('project', kind=tarfile.DIRTYPE)
        add('project/notes.txt', text(5000, 2))
        add('project/' + 'deep/' * 20 + 'long-name.txt', b'long path\n')
        add('project/latest', kind=tarfile.SYMTYPE, link='notes.txt')
        add('project/übersicht.md', '# Übersicht\n'.encode())
    return stream.getvalue()


tar = tar_bytes()
write('bundle.tar', tar)
write('bundle.tar.gz', gzip.compress(tar, compresslevel=9, mtime=UNIX))
write('gnu.tar', tar_bytes(tarfile.GNU_FORMAT))
# Stored deflate blocks (level 0) and two gzip members one after the other.
write('stored.tar.gz', gzip.compress(tar, compresslevel=0, mtime=UNIX))
write('members.tar.gz', gzip.compress(tar[:4096], mtime=UNIX) + gzip.compress(tar[4096:], mtime=UNIX))
# A damaged checksum in the trailer.
damaged = bytearray(gzip.compress(tar, mtime=UNIX))
damaged[-8] ^= 0xFF
write('damaged.tar.gz', bytes(damaged))


# A single compressed file with its name in the header (fixed Huffman codes: short input).
def gz_named(name, data):
    stream = io.BytesIO()
    with gzip.GzipFile(filename=name, mode='wb', fileobj=stream, mtime=UNIX) as g:
        g.write(data)
    return stream.getvalue()


write('report.gz', gz_named('report.txt', b'short report\n'))
# For the inflate test: every byte value, long matches, a distance of 32 KB.
pattern = bytes(range(256)) * 64 + text(40000, 3) + bytes(range(256)) * 64
write('pattern.bin.gz', gz_named('pattern.bin', pattern))


# ---------------------------------------------------------------- XZ, BZIP2, LZMA
# The decoder tests unpack these and compare with content.bin: text, every byte value, long
# matches, random bytes (stored LZMA2 chunks) and x86 calls (E8/E9 with addresses, for the
# branch filter).
def x86_code(n, seed):
    out, x = bytearray(), seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        if x % 5 == 0:
            out += bytes([0xE8 if x % 2 else 0xE9]) + struct.pack('<i', (x >> 4) % 200000 - 100000)
        else:
            out += bytes([0x55, 0x8B, 0xEC, 0x83, 0xC4, x & 0xFF, 0xC3][: 1 + x % 7])
    return bytes(out[:n])


def random_bytes(n, seed):
    out, x = bytearray(), seed
    for _ in range(n):
        x = (x * 6364136223846793005 + 1442695040888963407) & 0xFFFFFFFFFFFFFFFF
        out.append(x >> 56)
    return bytes(out)


content = text(150000, 5) + bytes(range(256)) * 100 + random_bytes(70000, 7) + x86_code(60000, 9) + text(20000, 6)
write('content.bin', content)
write('content.bin.xz', lzma.compress(content, check=lzma.CHECK_CRC64))
write('content-x86.bin.xz', lzma.compress(content, check=lzma.CHECK_CRC32,
                                          filters=[{'id': lzma.FILTER_X86}, {'id': lzma.FILTER_LZMA2, 'preset': 6}]))
write('content-two-streams.bin.xz', lzma.compress(content[:100000]) + b'\0' * 8 + lzma.compress(content[100000:]))
write('content.bin.lzma', lzma.compress(content, format=lzma.FORMAT_ALONE))  # size unknown: an end marker
write('content.bin.bz2', bz2.compress(content, compresslevel=1))  # blocks of 100 KB
write('content-two-streams.bin.bz2', bz2.compress(content[:50000]) + bz2.compress(content[50000:]))
write('bundle.tar.xz', lzma.compress(tar))
write('bundle.tar.bz2', bz2.compress(tar))
write('report.txt.bz2', bz2.compress(b'short report\n' * 3))


# ---------------------------------------------------------------- 7z
# Written here by hand (Python has no 7z writer): signature header, packed streams, header.
def num7(v):
    """7z's numbers: n leading one bits in the first byte for n more bytes."""
    for n in range(8):
        if v < 1 << (8 * n + 7 - n):
            first = ((0xFF << (8 - n)) & 0xFF) | (v >> (8 * n))
            return bytes([first]) + v.to_bytes(8, 'little')[:n]
    return b'\xFF' + struct.pack('<Q', v)


def bits(flags):
    out = bytearray((len(flags) + 7) // 8)
    for i, flag in enumerate(flags):
        if flag:
            out[i // 8] |= 0x80 >> (i % 8)
    return bytes(out)


COPY, LZMA, LZMA2, BCJ = b'\x00', b'\x03\x01\x01', b'\x21', b'\x03\x03\x01\x03'
DEFLATE, BZIP2, AES = b'\x04\x01\x08', b'\x04\x02\x02', b'\x06\xF1\x07\x01'
FILETIME = (UNIX + 11644473600) * 10000000


def coder(method, props=b''):
    return bytes([len(method) | (0x20 if props else 0)]) + method + (num7(len(props)) + props if props else b'')


def lzma1(data):
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=[{'id': lzma.FILTER_LZMA1, 'dict_size': 1 << 16}]), \
        bytes([0x5D]) + le32(1 << 16)


def lzma2(data, filters=()):
    raw = lzma.compress(data, format=lzma.FORMAT_RAW, filters=list(filters) + [{'id': lzma.FILTER_LZMA2, 'dict_size': 1 << 20}])
    return raw, bytes([16])  # 1 MB


class Folder:
    """Coders in 7z's order; `chain`: the second coder's output feeds the first (BCJ after LZMA2)."""
    def __init__(self, packed, coders, sizes, streams, contents=None):
        # contents: the files' bytes, for their CRCs in the substreams (none: no CRCs)
        self.packed, self.coders, self.sizes, self.streams, self.contents = packed, coders, sizes, streams, contents

    def record(self):
        out = num7(len(self.coders)) + b''.join(self.coders)
        if len(self.coders) == 2:
            out += num7(0) + num7(1)  # in 0 (first coder) reads out 1 (second coder); packed: in 1
        return out


def streams_info(position, folders, substreams=True, crcs=None):
    out = b'\x06' + num7(position) + num7(len(folders)) + b'\x09' + b''.join(num7(len(f.packed)) for f in folders) + b'\x00'
    out += b'\x07\x0B' + num7(len(folders)) + b'\x00' + b''.join(f.record() for f in folders)
    out += b'\x0C' + b''.join(num7(s) for f in folders for s in f.sizes)
    if crcs:
        out += b'\x0A\x01' + b''.join(le32(c) for c in crcs)
    out += b'\x00'
    if substreams:
        out += b'\x08\x0D' + b''.join(num7(len(f.streams)) for f in folders)
        out += b'\x09' + b''.join(num7(s) for f in folders for s in f.streams[:-1])
        if all(f.contents for f in folders):
            out += b'\x0A\x01' + b''.join(le32(zlib.crc32(c)) for f in folders for c in f.contents)
        out += b'\x00'
    return out + b'\x00'


def files_info(entries):
    """entries: (name, kind 'file'/'dir'/'empty', attributes)."""
    def prop(kind, data):
        return num7(kind) + num7(len(data)) + data
    empty = [kind != 'file' for _, kind, _ in entries]
    out = b'\x05' + num7(len(entries))
    if any(empty):
        out += prop(0x0E, bits(empty))
        out += prop(0x0F, bits([kind == 'empty' for _, kind, _ in entries if kind != 'file']))
    out += prop(0x11, b'\x00' + b''.join(name.encode('utf-16-le') + b'\0\0' for name, _, _ in entries))
    out += prop(0x14, b'\x01\x00' + struct.pack('<Q', FILETIME) * len(entries))
    out += prop(0x15, b'\x01\x00' + b''.join(le32(attributes) for _, _, attributes in entries))
    return out + b'\x00'


def sevenzip(folders, entries, encode_header=None):
    packed = b''.join(f.packed for f in folders)
    header = b'\x01\x04' + streams_info(0, folders) + files_info(entries) + b'\x00'
    if encode_header:  # the header packed like a file, a short header that says where
        data, props = encode_header(header)
        folder = Folder(data, [coder(LZMA if len(props) == 5 else AES, props)], [len(header)], [len(header)])
        header = b'\x17' + streams_info(len(packed), [folder], substreams=False, crcs=[zlib.crc32(header)])
        packed += data
    start = struct.pack('<QQI', len(packed), len(header), zlib.crc32(header))
    return b'7z\xbc\xaf\x27\x1c\x00\x04' + le32(zlib.crc32(start)) + start + packed + header


readme, csv, notes = text(5000, 11), b'name;value\nalpha;1\nbeta;2\n', text(20000, 12)
solid_data = readme + csv + notes
DIR, FILE = 0x10, 0x20
solid_entries = [('docs', 'dir', DIR), ('docs/readme.txt', 'file', FILE), ('data/Übersicht.csv', 'file', FILE),
                 ('notes.txt', 'file', FILE), ('empty.txt', 'empty', FILE)]
solid = sevenzip([Folder(lzma2(solid_data)[0], [coder(LZMA2, lzma2(solid_data)[1])], [len(solid_data)],
                         [len(readme), len(csv), len(notes)], [readme, csv, notes])],
                 solid_entries, encode_header=lzma1)
write('solid.7z', solid)

program = x86_code(30000, 21)
methods = [
    ('stored.txt', Folder(csv, [coder(COPY)], [len(csv)], [len(csv)])),
    ('lzma.txt', Folder(lzma1(readme)[0], [coder(LZMA, lzma1(readme)[1])], [len(readme)], [len(readme)])),
    ('program.bin', Folder(lzma2(program, [{'id': lzma.FILTER_X86}])[0], [coder(BCJ), coder(LZMA2, bytes([16]))],
                           [len(program), len(program)], [len(program)])),
    ('deflate.txt', Folder(zlib.compress(notes, 9)[2:-4], [coder(DEFLATE)], [len(notes)], [len(notes)])),
    ('bzip2.txt', Folder(bz2.compress(notes), [coder(BZIP2)], [len(notes)], [len(notes)])),
    ('secret.txt', Folder(random_bytes(64, 3), [coder(LZMA2, bytes([16])), coder(AES, b'\x13\x00' + b'\x11' * 16)], [48, 64], [48])),
]
write('methods.7z', sevenzip([f for _, f in methods], [(name, 'file', FILE) for name, _ in methods]))
write('encrypted-names.7z', sevenzip([methods[0][1]], [('stored.txt', 'file', FILE)],
                                     encode_header=lambda header: (random_bytes(len(header) + 16, 5), b'\x13\x00' + b'\x22' * 16)))
write('empty.7z', b'7z\xbc\xaf\x27\x1c\x00\x04' + le32(zlib.crc32(b'\0' * 20)) + b'\0' * 20)


# ---------------------------------------------------------------- OLE compound file
# Version 4 (4096-byte sectors), written by hand: sector 0 the FAT, 1 the directory, 2 the mini
# FAT, then the mini stream (small streams in 64-byte pieces) and a large stream in sectors.
def compound_file():
    SECTOR, FREE, END, FATSECT = 4096, 0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFD
    small = [('\x05SummaryInformation', b'summary ' * 12), ('inner.txt', b'inside a storage\n')]
    big = text(9000, 31)
    mini, mini_fat, starts = b'', [], []
    for _, data in small:
        starts.append(len(mini) // 64)
        pieces = (len(data) + 63) // 64
        mini_fat += [len(mini_fat) + i + 1 for i in range(pieces - 1)] + [END]
        mini += data.ljust(pieces * 64, b'\0')
    container = (len(mini) + SECTOR - 1) // SECTOR
    big_start = 3 + container
    big_sectors = (len(big) + SECTOR - 1) // SECTOR
    fat = [FATSECT, END, END] + [3 + i + 1 for i in range(container - 1)] + [END] \
        + [big_start + i + 1 for i in range(big_sectors - 1)] + [END]
    fat += [FREE] * (SECTOR // 4 - len(fat))

    def entry(name, kind, child=FREE, right=FREE, start=END, size=0, modified=0):
        encoded = (name + '\0').encode('utf-16-le') if name else b''
        return encoded.ljust(64, b'\0') + struct.pack('<HBB', len(encoded), kind, 1) + le32(FREE) + le32(right) + le32(child) \
            + b'\0' * 20 + struct.pack('<QQ', 0, modified) + le32(start) + struct.pack('<Q', size)
    # Root (0) -> SummaryInformation (1) -> Storage1 (2) -> big.bin (3) -> empty (5), Storage1 -> inner.txt (4).
    directory = entry('Root Entry', 5, child=1, start=3, size=len(mini)) \
        + entry(small[0][0], 2, right=2, start=starts[0], size=len(small[0][1])) \
        + entry('Storage1', 1, child=4, right=3, modified=FILETIME) \
        + entry('big.bin', 2, right=5, start=big_start, size=len(big)) \
        + entry(small[1][0], 2, start=starts[1], size=len(small[1][1])) \
        + entry('empty', 2)
    header = b'\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1' + b'\0' * 16 + struct.pack('<HHHHH', 0x3E, 4, 0xFFFE, 12, 6) + b'\0' * 6 \
        + le32(1) + le32(1) + le32(1) + le32(0) + le32(4096) + le32(2) + le32(1) + le32(END) + le32(0) \
        + le32(0) + le32(FREE) * 108
    return header.ljust(SECTOR, b'\0') + b''.join(le32(v) for v in fat) + directory.ljust(SECTOR, b'\0') \
        + b''.join(le32(v) for v in mini_fat + [FREE] * (SECTOR // 4 - len(mini_fat))) \
        + mini.ljust(container * SECTOR, b'\0') + big.ljust(big_sectors * SECTOR, b'\0')


write('storage.ole', compound_file())


# ---------------------------------------------------------------- programs with archives
def align(v, a): return (v + a - 1) // a * a


def pe(sections, overlay=b'', certificate=b''):
    """A small PE32 file: the sections at 0x200 steps, data after them, a signature at the end."""
    e_lfanew = 0x40
    optional_size = 0xE0
    first = align(e_lfanew + 24 + optional_size + 40 * len(sections), 0x200)
    table, body, offset = b'', b'', first
    for i, (name, data) in enumerate(sections):
        size = align(len(data), 0x200)
        table += name.ljust(8, b'\0') + le32(len(data)) + le32(0x1000 * (i + 1)) + le32(size) + le32(offset) + b'\0' * 12 + le32(0x40000040)
        body += data.ljust(size, b'\0')
        offset += size
    security = (first + len(body) + len(overlay), len(certificate)) if certificate else (0, 0)
    coff = struct.pack('<HHIIIHH', 0x14C, len(sections), 0, 0, 0, optional_size, 0x102)
    optional = struct.pack('<H', 0x10B) + b'\0' * 94
    directories = b''.join(le32(a) + le32(b) for a, b in [(0, 0)] * 4 + [security] + [(0, 0)] * 11)
    header = (b'MZ' + b'\0' * 58 + le32(e_lfanew)).ljust(e_lfanew, b'\0') + b'PE\0\0' + coff + optional + directories + table
    return header.ljust(first, b'\0') + body + overlay + certificate


def cabinet(name, content):
    name = name.encode() + b'\0'
    header_size, folder_size = 36, 8
    files_at = header_size + folder_size
    data_at = files_at + 16 + len(name)
    total = data_at + 8 + len(content)
    header = b'MSCF' + le32(0) + le32(total) + le32(0) + le32(files_at) + le32(0) + bytes([3, 1]) \
        + struct.pack('<HHHHH', 1, 1, 0, 0, 0)
    folder = le32(data_at) + struct.pack('<HH', 1, 0)
    entry = le32(len(content)) + le32(0) + struct.pack('<HHHH', 0, 0x5A6F, 0, 0x20) + name
    block = le32(0) + struct.pack('<HH', len(content), len(content)) + content
    return header + folder + entry + block


def sample(name):
    with open(os.path.join(ROOT, 'assets-test', 'binary-formats', name), 'rb') as f:
        return f.read()


code = b'\x55\x8B\xEC' + b'Rar!\x1a\x07\x01\x00' + b'7z\xbc\xaf\x27\x1c' + b'\xC3' * 64  # signatures in code are no archives
write('plain.exe', pe([(b'.text', code)]))
write('rar-sfx.exe', pe([(b'.text', code)], overlay=sample('archive5.rar')))
write('7z-sfx.exe', pe([(b'.text', code)], overlay=b';!@Install@!UTF-8!\nTitle="Demo"\n;!@InstallEnd@!\n' + solid))
write('iexpress.exe', pe([(b'.text', code), (b'.rsrc', b'resource directory' * 3 + cabinet('driver.inf', b'[Version]\n'))]))
write('burn.exe', pe([(b'.text', code), (b'.wixburn', b'\0' * 64)],
                     overlay=cabinet('ux.dll', b'user interface') + cabinet('package.msi', b'msi package data')))
write('signed-zip.exe', pe([(b'.text', code)], overlay=zip_bytes([('setup/readme.txt', b'signed\n', zipfile.ZIP_DEFLATED)]),
                           certificate=le32(0x30) + b'\0\2\2\0' + b'CERTIFICATE' * 4))
write('nsis.exe', pe([(b'.text', code)], overlay=le32(0) + b'\xEF\xBE\xAD\xDENullsoftInst' + le32(100) + le32(200) + b'\0' * 64))
# An MSI package (from make_msi_samples.py) after a bootstrapper program.
msi_path = os.path.join(OUT, 'msi', 'sample.msi')
if os.path.exists(msi_path):
    with open(msi_path, 'rb') as f:
        write('msi-in-exe.exe', pe([(b'.text', code)], overlay=f.read()))
print('archives written to', OUT)
