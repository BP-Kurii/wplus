"""Small sample files of the binary formats for tst_binaryformats.

Writes assets-test/binary-formats/<name> and expected.json (format id, sections and
field values the analysis must find). Uses real libraries where Python has them (gzip, tar,
zip, bz2, xz, sqlite3, py_compile, a test certificate); the other files are built by hand
after their specifications. Run from the project folder:

    python -I tools/testassets/make_binary_samples.py
"""
import base64
import bz2
import gzip
import io
import json
import lzma
import os
import py_compile
import sqlite3
import struct
import tarfile
import tempfile
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'binary-formats')
expected = {}


def write(name, data, fmt, sections=(), fields=None):
    with open(os.path.join(OUT, name), 'wb') as f:
        f.write(data)
    expected[name] = {'format': fmt, 'sections': list(sections), 'fields': fields or {}}


def le16(v): return struct.pack('<H', v)
def le32(v): return struct.pack('<I', v)
def le64(v): return struct.pack('<Q', v)
def be16(v): return struct.pack('>H', v)
def be32(v): return struct.pack('>I', v)
def be64(v): return struct.pack('>Q', v)
def uleb(v):
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


# ---------------------------------------------------------------- programs
def elf64():
    # Header, one program header, three sections (null, .text, .shstrtab).
    shstr = b'\0.text\0.shstrtab\0'
    text = b'\x90' * 16
    ph_off = 64
    text_off = ph_off + 56
    shstr_off = text_off + len(text)
    sh_off = (shstr_off + len(shstr) + 7) // 8 * 8
    ident = b'\x7fELF' + bytes([2, 1, 1, 0, 0]) + b'\0' * 7
    header = ident + struct.pack('<HHIQQQIHHHHHH', 2, 62, 1, 0x401000, ph_off, sh_off, 0, 64, 56, 1, 64, 3, 2)
    ph = struct.pack('<IIQQQQQQ', 1, 5, text_off, 0x401000, 0x401000, len(text), len(text), 0x1000)
    data = bytearray(header + ph + text + shstr)
    data += b'\0' * (sh_off - len(data))
    data += b'\0' * 64
    data += struct.pack('<IIQQQQIIQQ', 1, 1, 6, 0x401000, text_off, len(text), 0, 0, 16, 0)
    data += struct.pack('<IIQQQQIIQQ', 7, 3, 0, 0, shstr_off, len(shstr), 0, 0, 1, 0)
    return bytes(data)
write('hello.elf', elf64(), 'elf', ['Identification', 'ELF header', 'Program header: LOAD', 'Section header: .text', 'Section .text',
                                    'Section .shstrtab'],
      {'Machine': '62 (0x3E) = x86-64', 'Class': '2 = 64-bit', 'Entry': '0x401000'})

def macho64():
    seg_cmd = struct.pack('<II16sQQQQiiII', 0x19, 72 + 80, b'__TEXT', 0x100000000, 0x1000, 0, 0x1000, 5, 5, 1, 0)
    sect = struct.pack('<16s16sQQIIIIIIII', b'__text', b'__TEXT', 0x100000F00, 16, 0xF00, 4, 0, 0, 0x80000400, 0, 0, 0)
    uuid = struct.pack('<II', 0x1B, 24) + bytes(range(16))
    cmds = seg_cmd + sect + uuid
    header = struct.pack('<IiiIIIII', 0xFEEDFACF, 0x01000007, 3, 2, 2, len(cmds), 0x200085, 0)
    data = header + cmds
    return data + b'\0' * (0x1000 - len(data))
write('tool.macho', macho64(), 'macho', ['Mach-O header', 'Load commands', 'Segment __TEXT', 'Section __text', 'Load command: UUID'],
      {'CpuType': '16777223 (0x1000007) = x86-64', 'FileType': '2 = executable'})

def java_class():
    cp = [(1, 'Hello'), (7, 1), (1, 'java/lang/Object'), (7, 3), (3, 42), (5, 7)]
    out = bytearray(be32(0xCAFEBABE) + be16(0) + be16(65))
    count = 1 + sum(2 if t == 5 else 1 for t, _ in cp)
    out += be16(count)
    for tag, value in cp:
        out.append(tag)
        if tag == 1:
            b = value.encode()
            out += be16(len(b)) + b
        elif tag == 7:
            out += be16(value)
        elif tag == 3:
            out += be32(value)
        elif tag == 5:
            out += be64(value)
    out += be16(0x21) + be16(2) + be16(4) + be16(0)          # access, this, super, interfaces
    out += be16(0) + be16(0)                                 # fields, methods
    out += be16(1) + be16(1) + be32(2) + b'\0\1'             # one attribute
    return bytes(out)
write('Hello.class', java_class(), 'javaclass', ['Header', 'Constant pool', '#1 Utf8', '#6 Long', 'Class', 'Attributes'],
      {'MajorVersion': '65 (0x41) = Java 21', 'Text': 'Hello'})

def wasm():
    out = bytearray(b'\0asm' + le32(1))
    def section(sid, payload):
        return bytes([sid]) + uleb(len(payload)) + payload
    out += section(1, uleb(1) + b'\x60\x00\x00')              # type: () -> ()
    out += section(3, uleb(1) + uleb(0))                      # function
    name = b'run'
    out += section(7, uleb(1) + uleb(len(name)) + name + b'\x00' + uleb(0))
    out += section(10, uleb(1) + uleb(2) + b'\x00\x0b')       # code: no locals, end
    custom = uleb(4) + b'name' + b'\x00\x01'
    out += section(0, custom)
    return bytes(out)
write('module.wasm', wasm(), 'wasm', ['Header', 'type section', 'export section', 'Export run', 'Function body 0', 'Custom section: name'],
      {'Name': 'run'})

with tempfile.TemporaryDirectory() as tmp:
    source = os.path.join(tmp, 'hello.py')
    with open(source, 'w') as f:
        f.write('print("hello")\n')
    target = os.path.join(tmp, 'hello.pyc')
    py_compile.compile(source, cfile=target)
    write('hello.pyc', open(target, 'rb').read(), 'pyc', ['Header', 'Code object (marshal)'], {'Flags': 'timestamp'})

def dex():
    header = bytearray(b'dex\n035\0' + le32(0) + b'\0' * 20)
    strings_off = 0x70
    header += le32(0) + le32(0x70) + le32(0x12345678) + le32(0) + le32(0) + le32(0)
    header += le32(2) + le32(strings_off)                    # string ids
    header += le32(0) * 10                                   # types, protos, fields, methods, classes
    header += le32(8) + le32(strings_off + 8)                # data
    data = bytes(header) + le32(0x78) + le32(0x7C) + b'\x01a\0\0\x01b\0\0'
    data = bytearray(data)
    data[32:36] = le32(len(data))
    return bytes(data)
write('classes.dex', dex(), 'dex', ['Header', 'String ids', 'Data'], {'StringIds': '2'})

def dotnet():
    # PE32 with one .text section holding the CLR header and the metadata root.
    file_align = 0x200
    text_rva = 0x2000
    clr = struct.pack('<IHHII', 72, 2, 5, text_rva + 72, 0) + le32(1) + le32(0x06000001) + b'\0' * 48
    version = b'v4.0.30319\0\0'
    streams = [(b'#~', b'\0' * 24), (b'#Strings', b'\0Program\0Main\0\0\0\0'), (b'#GUID', bytes(16))]
    headers = b''
    body = b''
    header_size = 16 + len(version) + 4 + sum(8 + (len(n) + 4) // 4 * 4 for n, _ in streams)
    for name, data in streams:
        headers += le32(header_size + len(body)) + le32(len(data)) + name + b'\0' * ((len(name) + 4) // 4 * 4 - len(name))
        body += data
    metadata = b'BSJB' + le16(1) + le16(1) + le32(0) + le32(len(version)) + version + le16(0) + le16(len(streams)) + headers + body
    clr = clr[:12] + le32(len(metadata)) + clr[16:]
    text = clr + metadata
    text += b'\0' * ((file_align - len(text) % file_align) % file_align)
    dos = b'MZ' + b'\0' * 58 + le32(0x80)
    dos += b'\0' * (0x80 - len(dos))
    coff = b'PE\0\0' + struct.pack('<HHIIIHH', 0x14C, 1, 0, 0, 0, 224, 0x2102)
    optional = struct.pack('<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII', 0x10B, 8, 0, len(text), 0, 0, 0, text_rva, 0, 0x400000, 0x2000, file_align,
                           4, 0, 0, 0, 4, 0, 0, 0x4000, 0x200, 0, 3, 0x8540, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    directories = [(0, 0)] * 14 + [(text_rva, 72), (0, 0)]
    optional += b''.join(le32(a) + le32(b) for a, b in directories)
    section = b'.text\0\0\0' + le32(len(text)) + le32(text_rva) + le32(len(text)) + le32(0x200) + le32(0) * 3 + le32(0x60000020)
    headers_blob = dos + coff + optional + section
    headers_blob += b'\0' * (0x200 - len(headers_blob))
    return headers_blob + text
write('Library.dll', dotnet(), 'pe', ['CLR runtime header (.NET)', 'Metadata', 'Metadata root', '#~ stream (tables)', '#Strings stream (names)',
                                      '#GUID stream (GUIDs)'], {'Version': 'v4.0.30319', 'Flags': 'IL only'})

# ---------------------------------------------------------------- archives
buffer = io.BytesIO()
with gzip.GzipFile(filename='notes.txt', mode='wb', fileobj=buffer, mtime=1700000000) as g:
    g.write(b'hello gzip\n' * 20)
write('notes.txt.gz', buffer.getvalue(), 'gzip', ['Header', 'Compressed data', 'Trailer'], {'FileName': 'notes.txt', 'UncompressedSize': '220'})

buffer = io.BytesIO()
with tarfile.open(fileobj=buffer, mode='w', format=tarfile.USTAR_FORMAT) as t:
    for name, content in [('readme.txt', b'tar test\n'), ('data/values.csv', b'a,b\n1,2\n')]:
        info = tarfile.TarInfo(name)
        info.size = len(content)
        info.mtime = 1700000000
        t.addfile(info, io.BytesIO(content))
write('bundle.tar', buffer.getvalue(), 'tar', ['Entry: readme.txt', 'Entry: data/values.csv', 'End of archive'], {'Size': '9 ("'})

write('notes.txt.bz2', bz2.compress(b'hello bzip2\n' * 50), 'bzip2', ['Header', 'Compressed blocks'], {'BlockSize': '9 = 900 KB'})
write('notes.txt.xz', lzma.compress(b'hello xz\n' * 50), 'xz', ['Stream header', 'Blocks', 'Index', 'Stream footer'], {'Flags': 'CRC64'})

def sevenzip():
    packed = b'packed-data'
    next_header = b'\x01\x04\x06\x00'
    start = struct.pack('<QQI', len(packed), len(next_header), 0)
    return b"7z\xbc\xaf\x27\x1c" + bytes([0, 4]) + le32(0) + start + packed + next_header
write('archive.7z', sevenzip(), '7z', ['Signature header', 'Packed streams', 'Header'], {'Kind': 'header', 'NextHeaderSize': '4'})

def rar5():
    def block(htype, flags, fields, data=b''):
        body = uleb(htype) + uleb(flags) + (uleb(len(data)) if flags & 2 else b'') + fields
        return le32(0) + uleb(len(body)) + body + data
    name = b'hello.txt'
    file_fields = uleb(0) + uleb(5) + uleb(0x20) + uleb(0) + uleb(0) + uleb(len(name)) + name
    return (b'Rar!\x1a\x07\x01\x00' + block(1, 0, uleb(0)) + block(2, 2, file_fields, b'hello') + block(5, 0, uleb(0)))
write('archive5.rar', rar5(), 'rar5', ['Signature', 'main archive block', 'hello.txt', 'end of archive block'], {'Name': 'hello.txt'})

def rar4():
    marker = b'Rar!\x1a\x07\x00'
    archive = le16(0) + bytes([0x73]) + le16(0) + le16(13) + le16(0) + le32(0)
    name = b'old.txt'
    file_head = bytes([0x74]) + le16(0x8000) + le16(32 + len(name)) + le32(3) + le32(3) + bytes([2]) + le32(zlib.crc32(b'old')) + le32(0x5A6F0000) \
        + bytes([29, 0x30]) + le16(len(name)) + le32(0x20) + name
    return marker + archive + le16(0) + file_head + b'old' + le16(0) + bytes([0x7B]) + le16(0x4000) + le16(7)
write('archive4.rar', rar4(), 'rar4', ['marker block', 'archive block', 'File old.txt', 'end of archive block'], {'Method': 'store'})

def cab():
    name = b'hello.txt\0'
    content = b'hello cab'
    header_size = 36
    folder_off = header_size
    files_off = folder_off + 8
    data_off = files_off + 16 + len(name)
    total = data_off + 8 + len(content)
    header = b'MSCF' + le32(0) + le32(total) + le32(0) + le32(files_off) + le32(0) + bytes([3, 1]) + le16(1) + le16(1) + le16(0) + le16(0) + le16(0)
    folder = le32(data_off) + le16(1) + le16(0)
    file_entry = le32(len(content)) + le32(0) + le16(0) + le16(0x5A6F) + le16(0) + le16(0x20) + name
    block = le32(0) + le16(len(content)) + le16(len(content)) + content
    return header + folder + file_entry + block
write('setup.cab', cab(), 'cab', ['Header', 'Folder 0', 'Data blocks of folder 0', 'Files', 'hello.txt'], {'Compression': 'none'})

def zstd():
    content = b'hello zstd'
    frame = le32(0xFD2FB528) + bytes([0x20 | 0x00])  # single segment, 1-byte content size
    frame += bytes([len(content)])
    block = (len(content) << 3) | 1                  # raw, last
    return frame + struct.pack('<I', block)[:3] + content
write('notes.txt.zst', zstd(), 'zstd', ['Frame', 'Frame header', 'raw block'], {'ContentSize': str(len(b'hello zstd'))})

# ZIP with sizes after the data (flag 8), as streaming tools write it.
class Unseekable(io.RawIOBase):
    def __init__(self):
        self.data = bytearray()
    def writable(self):
        return True
    def write(self, b):
        self.data += b
        return len(b)
stream = Unseekable()
with zipfile.ZipFile(stream, 'w', compression=zipfile.ZIP_DEFLATED) as z:
    z.writestr('first.txt', 'first file ' * 20)
    z.writestr('second.txt', 'second file ' * 20)
write('streamed.zip', bytes(stream.data), 'zip', ['Local file: first.txt', 'Data descriptor', 'Local file: second.txt',
                                                  'Central directory: second.txt', 'End of central directory'], {})

# ---------------------------------------------------------------- media
def ico():
    png = bytes.fromhex('89504E470D0A1A0A') + be32(13) + b'IHDR' + be32(16) + be32(16) + bytes([8, 6, 0, 0, 0]) + be32(0) \
        + be32(0) + b'IEND' + be32(0)
    bmp = le32(40) + struct.pack('<ii', 1, 2) + le16(1) + le16(32) + le32(0) + le32(8) + b'\0' * 16 + b'\xff' * 8
    header = le16(0) + le16(1) + le16(2)
    off1 = 6 + 32
    off2 = off1 + len(png)
    entries = bytes([16, 16, 0, 0]) + le16(1) + le16(32) + le32(len(png)) + le32(off1)
    entries += bytes([1, 1, 0, 0]) + le16(1) + le16(32) + le32(len(bmp)) + le32(off2)
    return header + entries + png + bmp
write('app.ico', ico(), 'ico', ['Header', 'Directory entry 0', 'Image 0 (PNG)', 'Image 1 (bitmap)', 'BITMAPINFOHEADER'], {'Type': 'icon'})

def tiff():
    entries = [(256, 3, 1, 4), (257, 3, 1, 2), (259, 3, 1, 1), (271, 2, 6, None), (273, 4, 1, None)]
    ifd_off = 8
    count = len(entries)
    after = ifd_off + 2 + 12 * count + 4
    make_off = after
    strip_off = make_off + 6
    out = bytearray(b'II' + le16(42) + le32(ifd_off) + le16(count))
    for tag, typ, n, value in entries:
        if tag == 271:
            value = make_off
        if tag == 273:
            value = strip_off
        out += le16(tag) + le16(typ) + le32(n) + (le16(value) + b'\0\0' if typ == 3 else le32(value))
    out += le32(0) + b'Canon\0' + b'\x80' * 8
    return bytes(out)
write('scan.tif', tiff(), 'tiff', ['Header', 'IFD at 8', 'ImageWidth', 'Make', 'Make value'], {'Text': 'Canon'})

def riff(form, chunks):
    body = form
    for cid, data in chunks:
        body += cid + le32(len(data)) + data + (b'\0' if len(data) % 2 else b'')
    return b'RIFF' + le32(len(body)) + body
write('image.webp', riff(b'WEBP', [(b'VP8X', bytes([0x08]) + b'\0\0\0' + bytes([15, 0, 0, 15, 0, 0])), (b'VP8L', b'\x2f' + b'\0' * 9),
                                    (b'EXIF', b'II*\0' + le32(8))]),
      'webp', ['RIFF header', 'VP8X (extended)', 'VP8L (lossless image)', 'EXIF'], {'CanvasWidthMinus1': '15'})
avih = le32(33333) + le32(0) + le32(0) + le32(0x10) + le32(1) + le32(0) + le32(1) + le32(0) + le32(320) + le32(240) + b'\0' * 16
strl = b'strl' + b'strh' + le32(56) + b'vids' + b'MJPG' + b'\0' * 48
hdrl = b'hdrl' + b'avih' + le32(len(avih)) + avih + b'LIST' + le32(len(strl)) + strl
movi = b'movi' + b'00dc' + le32(4) + b'\xff\xd8\xff\xd9'
write('clip.avi', riff(b'AVI ', [(b'LIST', hdrl), (b'LIST', movi)]), 'avi', ['RIFF header', 'LIST hdrl', 'avih (main header)', 'LIST strl', 'LIST movi'],
      {'Width': '320', 'Type': 'video'})

def psd():
    header = b'8BPS' + be16(1) + b'\0' * 6 + be16(3) + be32(4) + be32(8) + be16(8) + be16(3)
    res = b'8BIM' + be16(1005) + b'\0\0' + be32(4) + b'\1\2\3\4'
    return header + be32(0) + be32(len(res)) + res + be32(0) + be16(0) + b'\0' * 96
write('picture.psd', psd(), 'psd', ['Header', 'Color mode data', 'Image resources', 'Resource resolution', 'Layer and mask information', 'Image data'],
      {'ColorMode': 'RGB'})

def box(btype, payload):
    return be32(8 + len(payload)) + btype + payload
mvhd = box(b'mvhd', bytes([0, 0, 0, 0]) + be32(3786000000) + be32(3786000000) + be32(1000) + be32(5000) + be32(0x10000) + be16(0x100) + b'\0' * 70)
hdlr = box(b'hdlr', b'\0' * 4 + be32(0) + b'vide' + b'\0' * 12 + b'VideoHandler\0')
mdhd = box(b'mdhd', bytes([0, 0, 0, 0]) + be32(0) + be32(0) + be32(90000) + be32(0) + be16(0x55C4) + be16(0))
trak = box(b'trak', box(b'mdia', mdhd + hdlr))
mp4 = box(b'ftyp', b'isom' + be32(512) + b'isomiso2mp41') + box(b'moov', mvhd + trak) + box(b'mdat', b'\0\1\2\3' * 4)
write('movie.mp4', mp4, 'isobmff', ['ftyp (file type) box', 'moov (movie) box', 'mvhd (movie header) box', 'trak (track) box', 'mdia (media) box', 'hdlr (handler) box', 'mdat (media data) box'],
      {'MajorBrand': 'isom = ISO media', 'HandlerType': 'vide = video', 'Timescale': '1000'})

def flac():
    streaminfo = be16(4096) + be16(4096) + b'\0\0\0' + b'\0\0\0' + struct.pack('>Q', (44100 << 44) | (1 << 41) | (15 << 36) | 1000) + b'\0' * 16
    vendor = b'w+ test'
    comment = b'TITLE=Song'
    vorbis = le32(len(vendor)) + vendor + le32(1) + le32(len(comment)) + comment
    out = b'fLaC' + bytes([0]) + struct.pack('>I', len(streaminfo))[1:] + streaminfo
    out += bytes([0x84]) + struct.pack('>I', len(vorbis))[1:] + vorbis
    return out + b'\xff\xf8' + b'\0' * 20
write('song.flac', flac(), 'flac', ['Signature', 'STREAMINFO (44100 Hz)', 'VORBIS_COMMENT block', 'TITLE=Song', 'Audio frames'], {})

def ogg_page(seq, flags, packet):
    segments = [255] * (len(packet) // 255) + [len(packet) % 255]
    return b'OggS' + bytes([0, flags]) + struct.pack('<qIII', 0, 0x1234, seq, 0) + bytes([len(segments)]) + bytes(segments) + packet
opus = ogg_page(0, 2, b'OpusHead' + bytes([1, 2]) + le16(312) + le32(48000) + le16(0) + b'\0') + ogg_page(1, 0, b'OpusTags' + le32(4) + b'test' + le32(0))
write('voice.opus', opus, 'ogg', ['Page 0: Opus header', 'Page 1: Opus tags', 'Packet data'], {'PageSequence': '1'})

def ebml(eid, payload):
    size = len(payload)
    return eid + bytes([0x80 | size]) + payload if size < 127 else eid + bytes([0x40 | (size >> 8), size & 0xFF]) + payload
header = ebml(b'\x1a\x45\xdf\xa3', ebml(b'\x42\x86', b'\x01') + ebml(b'\x42\x82', b'webm'))
info = ebml(b'\x15\x49\xa9\x66', ebml(b'\x2a\xd7\xb1', bytes.fromhex('0f4240')) + ebml(b'\x4d\x80', b'w+'))
track = ebml(b'\xae', ebml(b'\xd7', b'\x01') + ebml(b'\x86', b'V_VP9'))
cluster = ebml(b'\x1f\x43\xb6\x75', ebml(b'\xe7', b'\x00') + ebml(b'\xa3', b'\x81\x00\x00\x80' + b'\0' * 4))
segment = ebml(b'\x18\x53\x80\x67', info + ebml(b'\x16\x54\xae\x6b', track) + cluster)
write('video.webm', header + segment, 'matroska', ['EBML', 'DocType = webm', 'Segment', 'Info', 'TimestampScale = 1000000', 'Tracks',
                                                   'TrackEntry', 'CodecID = V_VP9', 'Cluster', 'SimpleBlock'], {})

midi = b'MThd' + be32(6) + be16(0) + be16(1) + be16(96) + b'MTrk' + be32(8) + b'\x00\x90\x3c\x40\x60\x80\x3c\x00'
write('tune.mid', midi, 'midi', ['MThd (header) chunk', 'MTrk (track) chunk'], {'Division': '0x60'})

# ---------------------------------------------------------------- documents, data, system
def pdf():
    objs = [b'1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n',
            b'2 0 obj\n<< /Type /Pages /Kids [] /Count 0 >>\nendobj\n',
            b'3 0 obj\n<< /Length 11 >>\nstream\nhello world\nendstream\nendobj\n']
    out = bytearray(b'%PDF-1.7\n')
    offsets = []
    for o in objs:
        offsets.append(len(out))
        out += o
    xref = len(out)
    out += b'xref\n0 4\n0000000000 65535 f \n' + b''.join(b'%010d 00000 n \n' % o for o in offsets)
    out += b'trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n' % xref
    return bytes(out)
write('document.pdf', pdf(), 'pdf', ['Header', 'Body', 'Object 1', 'Object 3', 'Stream data', 'Cross-reference table', 'Trailer', 'startxref'], {})

with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, 'notes.db')
    db = sqlite3.connect(path)
    db.execute('pragma page_size=1024')
    db.execute('create table notes(id integer primary key, text)')
    db.executemany('insert into notes(text) values (?)', [('note %d' % i,) for i in range(40)])
    db.commit()
    db.close()
    write('notes.sqlite', open(path, 'rb').read(), 'sqlite', ['Database header', 'Page 1: table leaf (schema)', 'Page 2: table leaf'],
          {'PageSize': '1024', 'TextEncoding': 'UTF-8'})

def ole():
    sector = 512
    header = bytearray(b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 16 + le16(0x3E) + le16(3) + le16(0xFFFE) + le16(9) + le16(6) + b'\0' * 6)
    header += le32(0) + le32(1) + le32(1) + le32(0) + le32(4096) + le32(0xFFFFFFFE) + le32(0) + le32(0xFFFFFFFE) + le32(0)
    header += le32(0) + le32(0xFFFFFFFF) * 108
    fat = le32(0xFFFFFFFD) + le32(0xFFFFFFFE) + le32(0xFFFFFFFE) + le32(0xFFFFFFFF) * 125
    def entry(name, etype, start, size):
        n = name.encode('utf-16-le') + b'\0\0'
        return n + b'\0' * (64 - len(n)) + le16(len(n)) + bytes([etype, 1]) + le32(0xFFFFFFFF) * 3 + b'\0' * 16 + le32(0) + le64(0) + le64(0) \
            + le32(start) + le64(size)
    directory = entry('Root Entry', 5, 0xFFFFFFFE, 0) + entry('Contents', 2, 2, 16) + b'\0' * 256
    return bytes(header) + fat + directory + b'contents-stream!' + b'\0' * (sector - 16)
write('legacy.doc', ole(), 'ole', ['Header', 'Directory (first sector)', 'Root Entry', 'Contents', 'Sector 0'], {'Type': 'stream'})

def ttf():
    head = be32(0x10000) + be32(0x10000) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(2048) + be64(3786000000) + be64(3786000000) \
        + struct.pack('>hhhh', 0, -200, 1000, 800) + be16(0) + be16(8) + struct.pack('>hhh', 2, 0, 0)
    family = 'Sample'.encode('utf-16-be')
    name = be16(0) + be16(1) + be16(18) + be16(3) + be16(1) + be16(0x409) + be16(1) + be16(len(family)) + be16(0) + family
    tables = [(b'head', head), (b'name', name)]
    offset = 12 + 16 * len(tables)
    directory = b''
    body = b''
    for tag, data in tables:
        directory += tag + be32(0) + be32(offset + len(body)) + be32(len(data))
        body += data + b'\0' * ((4 - len(data) % 4) % 4)
    return be32(0x10000) + be16(len(tables)) + be16(32) + be16(1) + be16(0) + directory + body
write('sample.ttf', ttf(), 'ttf', ['Offset table', 'Table record head (font header)', 'head (font header) table', 'name (naming) table', 'family: Sample'], {'UnitsPerEm': '2048'})

def woff():
    data = b'\x01\x02\x03\x04'
    header = b'wOFF' + be32(0x10000) + be32(44 + 20 + 4) + be16(1) + be16(0) + be32(100) + be16(1) + be16(0) + be32(0) * 3 + be32(0) * 2
    return header + b'glyf' + be32(64) + be32(4) + be32(10) + be32(0) + data
write('sample.woff', woff(), 'woff', ['Header', 'Table directory', 'Table record glyf (glyph data)', 'glyf (glyph data) table (compressed)'], {'Flavor': 'TrueType'})

def ip_udp():
    udp = be16(5353) + be16(53) + be16(8 + 4) + be16(0) + b'ping'
    ip = bytes([0x45, 0]) + be16(20 + len(udp)) + be16(1) + be16(0) + bytes([64, 17]) + be16(0) + bytes([192, 168, 1, 10]) + bytes([8, 8, 8, 8])
    eth = bytes.fromhex('001122334455') + bytes.fromhex('66778899aabb') + be16(0x0800)
    return eth + ip + udp
packet = ip_udp()
pcap = le32(0xA1B2C3D4) + le16(2) + le16(4) + le32(0) + le32(0) + le32(65535) + le32(1) + le32(1700000000) + le32(0) + le32(len(packet)) \
    + le32(len(packet)) + packet
write('traffic.pcap', pcap, 'pcap', ['Global header', 'Packets', 'Packet 0: UDP 5353 → 53', 'Ethernet', 'IPv4', 'UDP'],
      {'Source': '192.168.1.10', 'Destination': '8.8.8.8', 'LinkType': 'Ethernet'})
def ng_block(btype, body):
    body += b'\0' * ((4 - len(body) % 4) % 4)
    return le32(btype) + le32(len(body) + 12) + body + le32(len(body) + 12)
pcapng = ng_block(0x0A0D0D0A, le32(0x1A2B3C4D) + le16(1) + le16(0) + struct.pack('<q', -1)) + ng_block(1, le16(1) + le16(0) + le32(65535)) \
    + ng_block(6, le32(0) + le32(0) + le32(0) + le32(len(packet)) + le32(len(packet)) + packet)
write('traffic.pcapng', pcapng, 'pcapng', ['Blocks', 'Section header', 'Interface description', 'Enhanced packet', 'Packet 2: UDP 5353 → 53', 'IPv4'],
      {'Destination': '8.8.8.8'})

with open(os.path.join(ROOT, 'tests', 'data', 'tls', 'server.crt')) as f:
    pem = ''.join(line for line in f if not line.startswith('-----'))
write('server.cer', base64.b64decode(pem), 'der', ['SEQUENCE', 'OID 1.2.840.113549.1.1.11 (sha256WithRSAEncryption)', 'OID 2.5.4.3 (commonName)', 'UTCTime'],
      {'OID': 'sha256WithRSAEncryption'})

def lnk():
    flags = 0x1 | 0x2 | 0x20 | 0x80
    header = le32(0x4C) + bytes.fromhex('0114020000000000C000000000000046') + le32(flags) + le32(0x20) + le64(133000000000000000) * 3 \
        + le32(1234) + le32(0) + le32(1) + le16(0) + b'\0' * 10
    idlist = le16(6) + le16(4) + b'\x1f\x50' + le16(0)
    base = b'C:\\Tools\\tool.exe\0'
    linkinfo_body = le32(0x1C) + le32(1) + le32(0) + le32(0x1C) + le32(0) + le32(0x1C + len(base))
    linkinfo = le32(4 + len(linkinfo_body) + len(base) + 1) + linkinfo_body + base + b'\0'
    args = '--verbose'.encode('utf-16-le')
    return header + idlist + linkinfo + le16(len('--verbose')) + args + le32(0)
write('tool.lnk', lnk(), 'lnk', ['Header', 'Link target ID list', 'Link info: C:\\Tools\\tool.exe', 'Arguments: --verbose', 'Extra data'],
      {'ShowCommand': 'normal'})

def fstring(text):
    b = text.encode() + b'\0'
    return le32(len(b)) + b
def prop(name, ptype, body, size):
    return fstring(name) + fstring(ptype) + le32(size) + le32(0) + body
gvas = b'GVAS' + le32(2) + le32(522) + le16(4) + le16(27) + le16(2) + le32(0) + fstring('++UE4+Release-4.27') + le32(3) + le32(1) \
    + bytes(range(16)) + le32(5) + fstring('/Script/MyGame.MySaveGame')
gvas += prop('Coins', 'IntProperty', b'\0' + le32(250), 4)
gvas += prop('PlayerName', 'StrProperty', b'\0' + fstring('Hero'), len(fstring('Hero')))
gvas += prop('Alive', 'BoolProperty', b'\1\0', 0)
inner = prop('Level', 'IntProperty', b'\0' + le32(3), 4) + fstring('None')
gvas += prop('Stats', 'StructProperty', fstring('PlayerStats') + b'\0' * 16 + b'\0' + inner, len(inner))
gvas += fstring('None') + le32(0)
write('slot1.sav', gvas, 'gvas', ['Header', 'Properties', 'Coins: IntProperty = 250', 'PlayerName: StrProperty = Hero', 'Stats: StructProperty',
                                  'Level: IntProperty = 3', 'None (end of properties)'], {'SaveGameClass': '/Script/MyGame.MySaveGame'})
# The same content with another extension: recognized by its magic bytes.
write('slot1.dat', gvas, 'gvas', ['Coins: IntProperty = 250'], {})

# ================================================================ second set (2026-11-13)
import pickle
import zlib

# ---------------------------------------------------------------- Windows & system
def regf():
    base = bytearray(b'regf' + le32(1) + le32(1) + le64(133000000000000000) + le32(1) + le32(5) + le32(0) + le32(1) + le32(0x20) + le32(4096) + le32(1))
    base += 'test.dat'.encode('utf-16-le').ljust(64, b'\0')
    base += b'\0' * (4096 - len(base))
    name = b'Software'
    nk = b'nk' + le16(0x2C) + le64(0) + le32(0) + le32(0xFFFFFFFF) + le32(0) * 2 + le32(0xFFFFFFFF) * 2 + le32(1) + le32(0xC0) + le32(0xFFFFFFFF) \
        + le32(0xFFFFFFFF) + le32(0) * 5 + le16(len(name)) + le16(0) + name
    nk_cell = struct.pack('<i', -((4 + len(nk) + 7) // 8 * 8)) + nk
    nk_cell += b'\0' * ((-len(nk_cell)) % 8)
    vname = b'Version'
    vk = b'vk' + le16(len(vname)) + le32(0x80000004) + le32(5) + le32(4) + le16(1) + le16(0) + vname
    vk_cell = struct.pack('<i', -((4 + len(vk) + 7) // 8 * 8)) + vk
    vk_cell += b'\0' * ((-len(vk_cell)) % 8)
    cells = nk_cell + vk_cell
    free = 4096 - 32 - len(cells)
    cells += struct.pack('<i', free) + b'\0' * (free - 4)
    hbin = b'hbin' + le32(0) + le32(4096) + b'\0' * 8 + le64(0) + le32(0) + cells
    return bytes(base) + hbin
write('NTUSER.DAT', regf(), 'regf', ['Base block', 'Hive bin at 0', 'Key Software', 'Value Version', 'free cell'], {'FileName': 'test.dat'})

def evtx():
    header = b'ElfFile\0' + le64(0) + le64(0) + le64(2) + le32(128) + le16(1) + le16(3) + le16(4096) + le16(1) + b'\0' * 76 + le32(0) + le32(0)
    header += b'\0' * (4096 - len(header))
    chunk = b'ElfChnk\0' + le64(1) + le64(1) + le64(1) + le64(1) + le32(128) + le32(512) + le32(600) + le32(0) + b'\0' * 68 + le32(0) + le32(0)
    chunk += b'\0' * (512 - len(chunk))
    xml = b'\x0f\x01\x01\x00' + b'\0' * 20
    record = le32(0x2A2A) + le32(28 + len(xml) + 4) + le64(1) + le64(133000000000000000) + xml + le32(28 + len(xml) + 4)
    chunk += record
    chunk += b'\0' * (65536 - len(chunk))
    return header + chunk
write('System.evtx', evtx(), 'evtx', ['File header', 'Chunk 1–1', 'Chunk header', 'Event record 1', 'Event (binary XML)'], {'ChunkCount': '1'})

write('NOTEPAD.EXE-12345678.pf', b'MAM\x04' + le32(4000) + b'\x11' * 60, 'prefetch', ['Compressed header (Windows 10+)', 'Compressed data'],
      {'Algorithm': 'Xpress Huffman'})

def minidump():
    header = b'MDMP' + le16(0xA793) + le16(0) + le32(2) + le32(32) + le32(0) + le32(1700000000) + le64(0)
    sysinfo = le16(9) + le16(6) + le16(0x9E0A) + bytes([8, 1]) + le32(10) + le32(0) + le32(22631) + b'\0' * 40
    modules = le32(0) + b'\0' * 4
    directory = le32(7) + le32(len(sysinfo)) + le32(32 + 24) + le32(4) + le32(len(modules)) + le32(32 + 24 + len(sysinfo))
    return header + directory + sysinfo + modules
write('crash.dmp', minidump(), 'minidump', ['Header', 'Stream directory', 'Stream system info', 'system info stream', 'module list stream'],
      {'ProcessorArchitecture': 'x64', 'BuildNumber': '22631'})

def iso():
    pvd = bytearray(b'\x01CD001\x01\x00' + b'W+ TEST'.ljust(32) + b'SAMPLE_DISC'.ljust(32) + b'\0' * 8 + le32(20) + be32(20) + b'\0' * 32
                    + le16(1) + be16(1) + le16(1) + be16(1) + le16(2048) + be16(2048) + le32(10) + be32(10) + le32(18) + le32(0) + be32(19) + be32(0))
    pvd += bytes([34, 0]) + le32(19) + be32(19) + le32(2048) + be32(2048) + b'\0' * 7 + bytes([2]) + b'\0' * 6 + le16(1) + be16(1) + b'\0'
    pvd += b' ' * 128 * 4 + b' ' * 37 * 3 + b'0' * 17 * 4 + b'\x01'
    pvd += b'\0' * (2048 - len(pvd))
    term = b'\xffCD001\x01' + b'\0' * 2041
    return b'\0' * 32768 + bytes(pvd) + term + b'\0' * 2048 * 4
write('disc.iso', iso(), 'iso9660', ['System area', 'primary volume descriptor: SAMPLE_DISC', 'Root directory record', 'terminator volume descriptor'],
      {'LogicalBlockSize': '2048'})

def vhd_footer(dtype, offset):
    footer = b'conectix' + be32(2) + be32(0x10000) + be64(offset) + be32(0) + b'w+  ' + be32(0x10000) + b'Wi2k' + be64(1 << 20) + be64(1 << 20) \
        + be32(0x00100410) + be32(dtype) + be32(0) + bytes(range(16)) + b'\0'
    return footer + b'\0' * (512 - len(footer))
write('disk.vhd', b'\0' * 4096 + vhd_footer(2, 0xFFFFFFFFFFFFFFFF), 'vhd', ['Disk data', 'Footer'], {'DiskType': 'fixed'})

def vhdx():
    ident = b'vhdxfile' + 'w+ test'.encode('utf-16-le')
    ident += b'\0' * (65536 - len(ident))
    header = b'head' + le32(0) + le64(1) + bytes(16) * 3 + le16(0) + le16(1) + le32(1 << 20) + le64(1 << 20)
    header += b'\0' * (65536 - len(header))
    bat = bytes.fromhex('6677C22D23F600429D64115E9BFD4A08')
    meta = bytes.fromhex('06A27C8B90479A4BB8FE575F050F886E')
    regions = b'regi' + le32(0) + le32(2) + le32(0) + bat + le64(0x300000) + le32(0x100000) + le32(1) + meta + le64(0x200000) + le32(0x100000) + le32(1)
    regions += b'\0' * (65536 - len(regions))
    return ident + header + header + regions + regions
write('disk.vhdx', vhdx(), 'vhdx', ['File type identifier', 'Header 1', 'Header 2', 'Region table 1'], {'Creator': 'w+ test'})

# ---------------------------------------------------------------- games & engines
def unityfs():
    head = b'UnityFS\0' + be32(6) + b'5.x.x\0' + b'2021.3.5f1\0' + struct.pack('>q', 0) + be32(16) + be32(32) + be32(0x43)
    data = head + b'\x11' * 16 + b'\x22' * 40
    return data[:len(b'UnityFS\0') + 4 + 6 + 11] + struct.pack('>q', len(data)) + data[len(b'UnityFS\0') + 4 + 6 + 11 + 8:]
write('characters.bundle', unityfs(), 'unityfs', ['Header', 'Blocks info and directory (LZ4HC)', 'Data blocks'], {'UnityVersion': '5.x.x'})

def unity_assets():
    meta = b'2021.3.5f1\0' + le32(19) + b'\0' * 40
    body = be32(len(meta)) + be32(0) + be32(21) + be32(64 + len(meta)) + b'\0\0\0\0' + meta
    body += b'\0' * (64 + len(meta) - len(body)) + b'\x42' * 32
    return body[:4] + be32(len(body)) + body[8:]
write('sharedassets0.assets', unity_assets(), 'unityassets', ['Header', 'Metadata (types and objects)', 'Object data'],
      {'UnityVersion': '2021.3.5f1', 'TargetPlatform': 'Windows (64-bit)'})

def unreal_pak():
    data = b'file-data' * 4
    index = b'index-bytes'
    footer = bytes(16) + b'\0' + le32(0x5A6F12E1) + le32(8) + le64(len(data)) + le64(len(index)) + bytes(20) + b'Zlib'.ljust(32, b'\0') * 5
    return data + index + footer
write('Game-Windows.pak', unreal_pak(), 'unrealpak', ['File data', 'Index', 'Footer'], {'Version': '8', 'CompressionMethod': 'Zlib'})

def fstr(text):
    b = text.encode() + b'\0'
    return le32(len(b)) + b
def uasset():
    names = fstr('/Game/Hero') + le32(0) + fstr('BlueprintGeneratedClass') + le32(0)
    summary = le32(0x9E2A83C1) + struct.pack('<i', -7) + struct.pack('<i', 864) + struct.pack('<i', 522) + le32(0) + le32(0) + le32(0)
    summary += fstr('None') + le32(0x80000000)
    name_offset = len(summary) + 8
    summary += le32(2) + le32(name_offset)
    return summary + names + b'\0' * 32
write('Hero.uasset', uasset(), 'uasset', ['Package summary', 'Name table', '/Game/Hero', 'BlueprintGeneratedClass'], {'FileVersionUE4': '522'})

def godot():
    files = [('res://icon.png', b'\x89PNG' + b'\0' * 12), ('res://project.binary', b'ECFG' + b'\0' * 8)]
    header = b'GDPC' + le32(2) + le32(4) + le32(2) + le32(1) + le32(0) + le64(0) + b'\0' * 64
    entries = b''
    sizes = sum(4 + len(p.encode()) + 8 + 8 + 16 + 4 for p, _ in files)
    base = len(header) + 4 + sizes
    header = header[:24] + le64(base) + header[32:]
    blob = b''
    for path, data in files:
        pb = path.encode()
        entries += le32(len(pb)) + pb + le64(len(blob)) + le64(len(data)) + bytes(16) + le32(0)
        blob += data
    return header + le32(len(files)) + entries + blob
write('game.pck', godot(), 'godotpck', ['Header', 'Directory', 'res://icon.png', 'Data res://icon.png', 'Data res://project.binary'], {'GodotMajor': '4'})

def vpk():
    entry = lambda name, length: name + b'\0' + le32(0) + le16(0) + le16(0x7FFF) + le32(0) + le32(length) + le16(0xFFFF)
    tree = b'txt\0' + b'docs\0' + entry(b'readme', 5) + b'\0' + b'\0' + b'vmt\0' + b'materials\0' + entry(b'wall', 3) + b'\0' + b'\0' + b'\0'
    return le32(0x55AA1234) + le32(1) + le32(len(tree)) + tree + b'hello' + b'mat'
write('pak01_dir.vpk', vpk(), 'vpk', ['Header', 'Directory tree', '*.txt', 'docs', 'readme.txt', 'wall.vmt', 'File data'], {})

def vbsp():
    entities = b'{ "classname" "worldspawn" }\0'
    lumps = b''
    offset = 8 + 64 * 16 + 4
    for i in range(64):
        lumps += le32(offset if i == 0 else 0) + le32(len(entities) if i == 0 else 0) + le32(0) + b'\0' * 4
    return b'VBSP' + le32(20) + lumps + le32(1) + entities
write('map.bsp', vbsp(), 'vbsp', ['Header', 'Lump directory', 'Lump 0: entities', 'entities lump'], {})

def quake():
    data = b'hello quake'
    entry = b'maps/start.txt'.ljust(56, b'\0') + le32(12) + le32(len(data))
    return b'PACK' + le32(12 + len(data)) + le32(64) + data + entry
write('pak0.pak', quake(), 'quakepak', ['Header', 'Directory', 'maps/start.txt', 'Data maps/start.txt'], {})

def region():
    chunk = be32(6) + bytes([2]) + zlib.compress(b'x')[:5]
    loc = be32((2 << 8) | 1)
    header = loc + b'\0' * (4096 - 4) + be32(1700000000) + b'\0' * (4096 - 4)
    return header + chunk + b'\0' * (4096 - len(chunk))
write('r.0.0.mca', region(), 'mcregion', ['Chunk locations', 'Timestamps', 'Chunk 0'], {'Compression': 'zlib'})

def nbt_string(s):
    b = s.encode()
    return be16(len(b)) + b
nbt = bytes([10]) + nbt_string('Level') + bytes([3]) + nbt_string('Version') + be32(19133) + bytes([8]) + nbt_string('LevelName') + nbt_string('World') \
    + bytes([9]) + nbt_string('Pos') + bytes([6]) + be32(2) + struct.pack('>dd', 1.5, 64.0) + bytes([10]) + nbt_string('Player') + bytes([1]) \
    + nbt_string('OnGround') + b'\x01' + b'\0' + b'\0'
write('level.nbt', nbt, 'nbt', ['Compound Level', 'Int Version', 'String LevelName', 'List Pos', 'Compound Player', 'Byte OnGround', 'End'],
      {'Text': 'World'})

write('Game.rgss3a', b'RGSSAD\0\x03' + le32(0xDEADCAFE) + b'\x55' * 24, 'rgssad', ['Header', 'Encrypted entries'], {'Version': 'VX Ace'})

# ---------------------------------------------------------------- data & serialization
def pb_varint(v):
    return uleb(v)
pb = pb_varint((1 << 3) | 0) + pb_varint(150) + pb_varint((2 << 3) | 2) + pb_varint(5) + b'hello' + pb_varint((3 << 3) | 5) + le32(7)
write('message.pb', pb, 'protobuf', ['Field 1 (varint)', 'Field 2 (length-delimited)', 'Field 3 (32-bit)'], {'Value': '150'})

msgpack = bytes([0x82, 0xA4]) + b'name' + bytes([0xA3]) + b'w+!' + bytes([0xA3]) + b'ids' + bytes([0x93, 0x01, 0xCC, 0xC8, 0xCD]) + be16(1000)
write('data.msgpack', msgpack, 'msgpack', ['map', 'string "name"', 'string "w+!"', 'array', 'unsigned 200', 'unsigned 1000'], {})

cbor = bytes([0xA2, 0x64]) + b'name' + bytes([0x63]) + b'w+!' + bytes([0x63]) + b'ids' + bytes([0x83, 0x01, 0x18, 0xC8, 0x19]) + be16(1000)
write('data.cbor', cbor, 'cbor', ['map', 'text "name"', 'text "w+!"', 'array', 'unsigned'], {})

def bson_doc(elements):
    body = b''.join(elements) + b'\0'
    return le32(len(body) + 4) + body
def bson_str(name, value):
    v = value.encode() + b'\0'
    return b'\x02' + name.encode() + b'\0' + le32(len(v)) + v
inner = bson_doc([b'\x10' + b'0\0' + le32(1), b'\x10' + b'1\0' + le32(2)])
bson = bson_doc([bson_str('name', 'w+'), b'\x10count\0' + le32(42), b'\x04ids\0' + inner, b'\x08ok\0\x01'])
write('dump.bson', bson, 'bson', ['Document', 'name: string', 'count: int32', 'ids: array', 'ok: boolean'], {'Value': '42'})

meta = b'thrift-metadata'
write('table.parquet', b'PAR1' + b'\x15' * 20 + meta + le32(len(meta)) + b'PAR1', 'parquet',
      ['Magic', 'Column chunks (row groups)', 'File metadata (Thrift)', 'Footer'], {'MetadataLength': str(len(meta))})

def zz(v):
    return uleb((v << 1) ^ (v >> 63))
def avro_bytes(b):
    return zz(len(b)) + b
schema = b'{"type":"long"}'
sync = bytes(range(16))
avro = b'Obj\x01' + zz(2) + avro_bytes(b'avro.schema') + avro_bytes(schema) + avro_bytes(b'avro.codec') + avro_bytes(b'null') + b'\0' + sync
records = zz(1) + zz(2) + zz(3)
avro += zz(3) + zz(len(records)) + records + sync
write('records.avro', avro, 'avro', ['Header', 'Metadata', 'avro.schema', 'avro.codec', 'Data block (3 objects)'], {'Value': '{"type":"long"}'})

ps = b'\x08\x10\x10\x00\x18\x80\x80\x04\x22\x02\x00\x0c\x82\xf4\x03\x03ORC'
write('table.orc', b'ORC' + b'\x0c' * 30 + ps + bytes([len(ps)]), 'orc', ['Magic', 'Stripes, metadata and footer', 'Postscript (protobuf)'], {})

hdf5 = b'\x89HDF\r\n\x1a\n' + bytes([0, 0, 0, 0, 0, 8, 8, 0]) + le16(4) + le16(16) + le32(0) + le64(0) + le64(0xFFFFFFFFFFFFFFFF) + le64(200) \
    + le64(0xFFFFFFFFFFFFFFFF) + b'\0' * 120
write('measurements.h5', hdf5, 'hdf5', ['Superblock', 'Objects and data'], {'SizeOfOffsets': '8'})

header = b"{'descr': '<f8', 'fortran_order': False, 'shape': (3,), }"
header += b' ' * ((64 - (10 + len(header) + 1) % 64) % 64) + b'\n'
write('values.npy', b'\x93NUMPY\x01\x00' + le16(len(header)) + header + struct.pack('<3d', 1, 2, 3), 'npy', ['Header', 'Array data'],
      {'Description': "'descr': '<f8'"})

write('state.pkl', pickle.dumps({'name': 'w+', 'values': list(range(10))}, protocol=5), 'pickle', ['Protocol', 'Frame (50 bytes)', 'Opcodes'], {'Version': '5'})

pack = b'PACK' + be32(2) + be32(1) + bytes([0x35]) + zlib.compress(b'hello') + bytes(20)
write('objects.pack', pack, 'gitpack', ['Header', 'Objects (zlib-compressed), first: blob', 'Checksum'], {'Objects': '1'})

def git_index():
    path = b'src/main.cpp'
    entry = le32(0) * 0 + be32(1700000000) + be32(0) + be32(1700000000) + be32(0) + be32(0) + be32(0) + be32(0o100644) + be32(0) + be32(0) + be32(12) \
        + bytes(20) + be16(len(path)) + path
    entry += b'\0' * (8 - len(entry) % 8)
    ext = b'TREE' + be32(6) + b'\0' + b'1 0\n' + b'\0'
    return b'DIRC' + be32(2) + be32(1) + entry + ext + bytes(20)
write('index', git_index(), 'gitindex', ['Header', 'Entries', 'src/main.cpp', 'Extension TREE (cache tree)', 'Checksum'], {})

# ---------------------------------------------------------------- media & documents
def iff_chunk(cid, data):
    return cid + be32(len(data)) + data + (b'\0' if len(data) % 2 else b'')
comm = be16(2) + be32(4) + be16(16) + bytes.fromhex('400EAC44000000000000')
aiff = iff_chunk(b'FORM', b'AIFF' + iff_chunk(b'COMM', comm) + iff_chunk(b'NAME', b'w+ test') + iff_chunk(b'SSND', be32(0) + be32(0) + b'\0' * 16))
write('tone.aiff', aiff, 'aiff', ['FORM AIFF (audio)', 'COMM (common)', 'NAME', 'SSND (sound data)'], {'Channels': '2'})

info = be16(800) + be16(600) + bytes([26, 0]) + le16(300) + bytes([22, 1])
djvu = b'AT&T' + iff_chunk(b'FORM', b'DJVU' + iff_chunk(b'INFO', info) + iff_chunk(b'Sjbz', b'\x01' * 8))
write('page.djvu', djvu, 'djvu', ['Signature', 'FORM DJVU (single page)', 'INFO (page info)', 'Sjbz (bitonal image)'], {'Dpi': '300'})

write('beep.au', b'.snd' + be32(32) + be32(8) + be32(3) + be32(8000) + be32(1) + b'w+ test\0' + b'\0\x10' * 4, 'au',
      ['Header', 'Annotation', 'Audio data'], {'Encoding': 'linear 16-bit', 'SampleRate': '8000'})

def swf():
    rect = bytes([0x50, 0x00, 0x02, 0x1C, 0x20, 0x00])  # nbits = 10: 45 bits
    tags = le16((9 << 6) | 3) + b'\xff\xff\xff' + le16((1 << 6) | 0) + le16(0)
    body = rect + le16(0x1800) + le16(1) + tags
    return b'FWS' + bytes([10]) + le32(8 + len(body)) + body
write('movie.swf', swf(), 'swf', ['Header', 'Movie header', 'SetBackgroundColor', 'ShowFrame', 'End'], {'Signature': 'uncompressed'})

def flv():
    script = b'\x02\x00\x0aonMetaData' + b'\x08' + be32(0) + b'\x00\x00\x09'
    tag = bytes([18]) + struct.pack('>I', len(script))[1:] + b'\0\0\0\0' + b'\0\0\0' + script
    video = bytes([9]) + struct.pack('>I', 5)[1:] + b'\0\0\0\0' + b'\0\0\0' + b'\x17\x00\x00\x00\x00'
    return b'FLV\x01\x05' + be32(9) + be32(0) + tag + be32(len(tag)) + video + be32(len(video))
write('clip.flv', flv(), 'flv', ['Header', 'script data tag', 'video tag'], {'Flags': 'audio and video'})

def ts_packet(pid, adaptation=False):
    header = 0x47000000 | (pid << 8) | (0x30 if adaptation else 0x10)
    body = be32(header)
    if adaptation:
        body += bytes([7]) + b'\x10' + b'\0' * 6
    return body + b'\xff' * (188 - len(body))
write('stream.ts', ts_packet(0) + ts_packet(4096, True) + ts_packet(8191), 'mpegts', ['Packet PID 0 (PAT)', 'Packet PID 4096', 'Packet PID 8191 (null)'], {})

def icc():
    tags = [(b'desc', b'desc' + b'\0' * 8 + b'sRGB'), (b'wtpt', b'XYZ ' + b'\0' * 16)]
    table = be32(len(tags))
    offset = 128 + 4 + 12 * len(tags)
    data = b''
    for sig, body in tags:
        table += sig + be32(offset + len(data)) + be32(len(body))
        data += body + b'\0' * ((-len(body)) % 4)
    header = be32(0) + b'lcms' + be32(0x04300000) + b'mntr' + b'RGB ' + b'XYZ ' + b'\0' * 12 + b'acsp' + b'MSFT' + be32(0) + b'\0' * 4 + be32(0) \
        + be64(0) + be32(0) + b'\0' * 12 + b'w+  ' + b'\0' * 16 + b'\0' * 28
    whole = header + table + data
    return be32(len(whole)) + whole[4:]
write('sRGB.icc', icc(), 'icc', ['Header', 'Tag table', 'Tag desc (description)', 'desc (description)'], {'DeviceClass': 'display'})

def chm():
    header = b'ITSF' + le32(3) + le32(96) + le32(1) + be32(0) + le32(0x409) + bytes(16) + bytes(16) + le64(96) + le64(24) + le64(120) + le64(84) + le64(204)
    return header + b'\xfe\x01' * 12 + b'ITSP' + b'\0' * 80 + b'content'
write('help.chm', chm(), 'chm', ['Header', 'Header section 0', 'Directory (ITSP)', 'Content'], {})

def jp2():
    box = lambda t, d: be32(8 + len(d)) + t + d
    ihdr = be32(64) + be32(48) + be16(3) + bytes([7, 7, 0, 0])
    return b'\0\0\0\x0cjP  \r\n\x87\n' + box(b'ftyp', b'jp2 ' + be32(0) + b'jp2 ') + box(b'jp2h', box(b'ihdr', ihdr)) + box(b'jp2c', b'\xff\x4f\xff\x51' + b'\0' * 8)
write('photo.jp2', jp2(), 'jp2', ['jP   (signature) box', 'ftyp (file type) box', 'jp2h (header) box', 'ihdr (image header) box', 'jp2c (codestream) box'],
      {'Width': '48'})

def exr():
    attr = lambda name, typ, value: name + b'\0' + typ + b'\0' + le32(len(value)) + value
    header = attr(b'compression', b'compression', b'\x03') + attr(b'dataWindow', b'box2i', struct.pack('<4i', 0, 0, 15, 15)) + attr(b'owner', b'string', b'w+')
    return le32(20000630) + bytes([2, 0, 0, 0]) + header + b'\0' + b'\0' * 64
write('render.exr', exr(), 'exr', ['Magic and version', 'Header', 'compression (compression)', 'dataWindow (box2i)', 'owner (string)'],
      {'Value': 'ZIP'})

def dds():
    pf = le32(32) + le32(4) + b'DXT5' + le32(0) * 5
    header = b'DDS ' + le32(124) + le32(0x81007) + le32(64) + le32(64) + le32(4096) + le32(0) + le32(1) + b'\0' * 44 + pf + le32(0x1000) + le32(0) * 4
    return header + b'\x55' * 4096
write('texture.dds', dds(), 'dds', ['Header', 'Pixel format', 'Surface data'], {'FourCC': 'DXT5 = BC3'})

ktx2 = b'\xabKTX 20\xbb\r\n\x1a\n' + le32(37) + le32(1) + le32(16) + le32(16) + le32(0) + le32(0) + le32(1) + le32(1) + le32(2) + le32(0) * 4 + le64(0) * 2
ktx2 += le64(104) + le64(64) + le64(64) + b'\x22' * 64
write('texture.ktx2', ktx2, 'ktx', ['Header (KTX 2)', 'Level index', 'Level 0'], {'Supercompression': 'Zstandard'})

def blend():
    block = lambda code, data: code + le32(len(data)) + le64(0x1000) + le32(0) + le32(1) + data
    return b'BLENDER-v300' + block(b'REND', b'\0' * 72) + block(b'GLOB', b'\0' * 32) + block(b'DNA1', b'SDNANAME' + b'\0' * 8) + block(b'ENDB', b'')
write('scene.blend', blend(), 'blend', ['Header', 'REND (render) block', 'GLOB (global) block', 'DNA1 (structure DNA) block', 'ENDB (end) block'],
      {'PointerSize': '8 bytes', 'Version': '300'})

# ---------------------------------------------------------------- GVAS with maps, sets, text, arrays
def prop2(name, ptype, header, body):
    return fstr(name) + fstr(ptype) + le32(len(body)) + le32(0) + header + body
g = b'GVAS' + le32(3) + le32(522) + le32(1009) + le16(5) + le16(4) + le16(2) + le32(0) + fstr('++UE5+Release-5.4') + le32(3) + le32(0) \
    + fstr('/Script/MyGame.ProfileSave')
g += prop2('Scores', 'MapProperty', fstr('StrProperty') + fstr('IntProperty') + b'\0', le32(0) + le32(2) + fstr('alice') + le32(10) + fstr('bob') + le32(7))
g += prop2('Unlocked', 'SetProperty', fstr('NameProperty') + b'\0', le32(0) + le32(2) + fstr('Sword') + fstr('Shield'))
g += prop2('Title', 'TextProperty', b'\0', le32(0) + bytes([0]) + fstr('UI') + fstr('TitleKey') + fstr('The Hero'))
g += prop2('Levels', 'ArrayProperty', fstr('IntProperty') + b'\0', le32(3) + le32(1) + le32(2) + le32(5))
g += prop2('Position', 'StructProperty', fstr('Vector') + bytes(16) + b'\0', struct.pack('<3d', 1.0, 2.0, 3.0))
g += fstr('None') + le32(0)
write('profile.sav', g, 'gvas', ['Header', 'Scores: MapProperty', 'Entry 0', 'Unlocked: SetProperty', 'Title: TextProperty = The Hero',
                                 'Levels: ArrayProperty', 'Value: Vector', 'None (end of properties)'],
      {'Key': 'alice', 'Element': 'Shield', 'Z': '3'})
# An FString whose length is wrong: read up to its NUL, the next property still found.
broken = b'GVAS' + le32(2) + le32(522) + le16(4) + le16(27) + le16(2) + le32(0) + fstr('++UE4+Release-4.27') + le32(3) + le32(0) + fstr('/Script/X.Save')
bad = b'Hello\0'
broken += fstr('Greeting') + fstr('StrProperty') + le32(4 + len(bad)) + le32(0) + b'\0' + le32(len(bad) + 3) + bad
broken += fstr('Count') + fstr('IntProperty') + le32(4) + le32(0) + b'\0' + le32(5) + fstr('None') + le32(0)
write('broken-length.sav', broken, 'gvas', ['Greeting: StrProperty = Hello', 'Count: IntProperty = 5', 'None (end of properties)'], {})

# ---------------------------------------------------------------- more formats
def ar_member(name, data):
    header = name.ljust(16).encode() + b'1700000000'.ljust(12) + b'0'.ljust(6) + b'0'.ljust(6) + b'100644'.ljust(8) \
        + str(len(data)).encode().ljust(10) + b'`\n'
    return header + data + (b'\n' if len(data) % 2 else b'')
deb = b'!<arch>\n' + ar_member('debian-binary', b'2.0\n') + ar_member('control.tar.gz', b'abcde') + ar_member('data.tar.xz', b'xz')
write('package.deb', deb, 'ar', ['Signature', 'Member debian-binary', 'Member control.tar.gz', 'Member data.tar.xz', 'Header', 'Content'],
      {'Name': 'control.tar.gz', 'Size': '5'})

def cpio_entry(name, data, mode=0o100644):
    fields = [1, mode, 0, 0, 1, 1700000000, len(data), 0, 0, 0, 0, len(name) + 1, 0]
    header = b'070701' + b''.join(b'%08X' % v for v in fields)
    entry = header + name.encode() + b'\0'
    entry += b'\0' * ((4 - len(entry) % 4) % 4)
    entry += data + b'\0' * ((4 - len(data) % 4) % 4)
    return entry
cpio = cpio_entry('hello.txt', b'Hello, cpio!\n') + cpio_entry('bin', b'', 0o40755) + cpio_entry('TRAILER!!!', b'')
cpio += b'\0' * (512 - len(cpio) % 512)
write('initrd.cpio', cpio, 'cpio', ['Entry hello.txt', 'Entry bin', 'Entry TRAILER!!!', 'Header', 'Content', 'Padding'],
      {'Name': 'hello.txt', 'FileSize': '0000000D'})

def rpm_header(entries):
    index, store = b'', b''
    for tag, kind, value in entries:
        if kind == 6:
            data = value.encode() + b'\0'
        else:
            store += b'\0' * ((4 - len(store) % 4) % 4)
            data = be32(value)
        index += be32(tag) + be32(kind) + be32(len(store)) + be32(1)
        store += data
    return b'\x8e\xad\xe8\x01' + bytes(4) + be32(len(entries)) + be32(len(store)) + index + store
lead = b'\xed\xab\xee\xdb' + bytes([3, 0]) + be16(0) + be16(1) + b'hello-1.0-1'.ljust(66, b'\0') + be16(1) + be16(5) + bytes(16)
sig = rpm_header([(1000, 4, 1234)])
sig += b'\0' * ((8 - len(sig) % 8) % 8)
rpm = lead + sig + rpm_header([(1000, 6, 'hello'), (1001, 6, '1.0'), (1004, 6, 'A friendly greeting'), (1009, 4, 42)]) + b'\x1f\x8b' + bytes(20)
write('hello.rpm', rpm, 'rpm', ['Lead', 'Signature', 'Header', 'Name = hello', 'Version = 1.0', 'Summary = A friendly greeting', 'Size = 42',
                                'Payload (compressed cpio archive)'], {'Name': 'hello-1.0-1', 'Tag': 'Summary'})

lz4 = le32(0x184D2204) + bytes([0x64, 0x40, 0xa7]) + le32(5 | 0x80000000) + b'hello' + le32(3) + b'abc' + le32(0) + le32(0xDEADBEEF)
write('notes.txt.lz4', lz4, 'lz4', ['Frame header', 'Block 0 (stored)', 'Block 1 (compressed)', 'End mark', 'Content checksum'],
      {'Size': '5'})

luac = b'\x1bLua' + bytes([0x54, 0]) + b'\x19\x93\r\n\x1a\n' + bytes([4, 8, 8]) + le64(0x5678) + struct.pack('<d', 370.5) + bytes([1]) + b'\x00' * 16
write('script.luac', luac, 'luac', ['Header', 'Main function'], {'Version': 'Lua 5.4', 'IntegerSize': '8'})

things = struct.pack('<5h', 64, -32, 90, 1, 7) + struct.pack('<5h', 128, 0, 0, 3004, 7)
vertexes = struct.pack('<4h', 0, 0, 64, 64)
lumps = [(b'MAP01', b''), (b'THINGS', things), (b'VERTEXES', vertexes)]
wad_data, wad_dir = b'', b''
for name, data in lumps:
    wad_dir += le32(12 + len(wad_data) if data else 0) + le32(len(data)) + name.ljust(8, b'\0')
    wad_data += data
wad = b'PWAD' + le32(len(lumps)) + le32(12 + len(wad_data)) + wad_data + wad_dir
write('level.wad', wad, 'wad', ['Header', 'Directory', 'Entry THINGS', 'Lump THINGS', 'Thing 1', 'Lump VERTEXES', 'Vertex 1'],
      {'Kind': 'PWAD', 'Type': '3004'})

gltf_json = b'{"asset":{"version":"2.0"},"buffers":[{"byteLength":8}]}'
gltf_json += b' ' * ((4 - len(gltf_json) % 4) % 4)
glb_bin = bytes(range(8))
glb_body = le32(len(gltf_json)) + b'JSON' + gltf_json + le32(len(glb_bin)) + b'BIN\0' + glb_bin
glb = b'glTF' + le32(2) + le32(12 + len(glb_body)) + glb_body
write('model.glb', glb, 'glb', ['Header', 'Chunks', 'JSON (scene) chunk', 'BIN (buffer) chunk'], {'JSON': '"version":"2.0"', 'Version': '2'})

def qcow2():
    header = b'QFI\xfb' + be32(3) + be64(0x1000) + be32(8) + be32(16) + be64(64 << 20) + be32(0) + be32(1) + be64(0x30000) \
        + be64(0x10000) + be32(1) + be32(0) + be64(0) + be64(0) + be64(0) + be64(0) + be32(4) + be32(104)
    ext = be32(0xE2792ACA) + be32(5) + b'qcow2' + b'\0' * 3 + be32(0) + be32(0)
    image = bytearray(0x30000 + 8)
    image[0:len(header)] = header
    image[104:104 + len(ext)] = ext
    image[0x1000:0x1008] = b'base.img'
    image[0x10000:0x10008] = be64(0x20000)
    image[0x30000:0x30008] = be64(0x80000000_00040000)
    return bytes(image)
write('disk.qcow2', qcow2(), 'qcow2', ['Header', 'Header extensions', 'Extension backing file format', 'Backing file name', 'L1 table',
                                       'Refcount table'], {'Format': 'qcow2', 'Name': 'base.img', 'ClusterBits': '16'})

def vmdk():
    header = b'KDMV' + le32(1) + le32(3) + le64(2048) + le64(128) + le64(1) + le64(1) + le32(512) + le64(0) + le64(2) + le64(128) \
        + bytes([0]) + b'\n \r\n' + le16(0)
    header = header.ljust(512, b'\0')
    descriptor = b'# Disk DescriptorFile\nversion=1\ncreateType="monolithicSparse"\n'.ljust(512, b'\0')
    directory = le32(3).ljust(512, b'\0')
    return header + descriptor + directory
write('disk.vmdk', vmdk(), 'vmdk', ['Header', 'Descriptor', 'Grain directory'], {'Text': 'monolithicSparse', 'GrainSize': '128'})

png1 = b'\x89PNG\r\n\x1a\n' + bytes(8)
icns_body = b'TOC ' + be32(16) + b'ic07' + be32(8 + len(png1)) + b'ic07' + be32(8 + len(png1)) + png1 + b'is32' + be32(12) + bytes(4)
icns = b'icns' + be32(8 + len(icns_body)) + icns_body
write('app.icns', icns, 'icns', ['Header', 'Icons', 'TOC (table of contents)', 'ic07 (128x128)', 'Image (PNG)', 'is32 (16x16 RGB)'],
      {'Type': 'ic07'})

def res_chunk(ctype, header_fields, body):
    header_size = 8 + len(header_fields)
    return le16(ctype) + le16(header_size) + le32(header_size + len(body)) + header_fields + body
pool = res_chunk(1, le32(2) + le32(0) + le32(0x100) + le32(28 + 8) + le32(0), le32(0) + le32(10) + b'\x07\x07android\0' + b'\x08\x08manifest\0' + b'\0\0')
resmap = res_chunk(0x180, b'', le32(0x0101021b))
element = res_chunk(0x102, le32(1) + le32(0xFFFFFFFF),
                    le32(0xFFFFFFFF) + le32(1) + le16(20) + le16(20) + le16(1) + le16(0) + le16(0) + le16(0)
                    + le32(0) + le32(0) + le32(0xFFFFFFFF) + le16(8) + bytes([0, 0x10]) + le32(30))
end = res_chunk(0x103, le32(2) + le32(0xFFFFFFFF), le32(0xFFFFFFFF) + le32(1))
axml = res_chunk(3, b'', pool + resmap + element + end)
write('AndroidManifest.bin', axml, 'androidres', ['XML document', 'String pool', 'Resource map', 'Start element', 'Attribute 0', 'End element'],
      {'Flags': 'UTF-8', 'DataType': 'decimal'})

with open(os.path.join(OUT, 'expected.json'), 'w', encoding='utf-8', newline='\n') as f:
    json.dump(expected, f, indent=1, ensure_ascii=False)
    f.write('\n')
print(len(expected), 'samples')
