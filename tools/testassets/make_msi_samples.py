"""MSI and CAB samples for tst_archives, written by Windows' own tools (never installed).

Windows only (ctypes on msi.dll, makecab.exe). Writes:
- assets-test/archives/msi/sample.msi: the tables File, Component, Directory and Media with
  standard folders, a "." folder, short|long names, an umlaut, four files in an embedded
  cabinet (MSZIP, the stream "data.cab") and one outside the package. make_archive_samples.py
  puts it into a program afterwards (msi-in-exe.exe).
- assets-test/archives/msi/mszip.cab: two files over several MSZIP blocks (later blocks refer
  to earlier ones), and lzx.cab, the same with LZX (window 2^21).
- lzx15.cab and lzx18.cab: LZX with windows of 2^15 and 2^18 bytes over code-like bytes (E8
  calls: the x86 translation), noise and text, the same three files (code.bin, noise.bin,
  text.txt; x86_like/noise below, tst_archives builds the same).
- assets-test/archives/ppmd.7z and deflate64.7z: first.txt and second.txt as in lzx.cab, packed
  with PPMd (our own decoder) and Deflate64 (what our decoders leave to other programs) by an
  installed 7-Zip (skipped without 7-Zip).
File contents: msi_content(name, size) below; tst_archives builds the same.

    python -I tools/testassets/make_msi_samples.py [--cabinets-only]
"""
import ctypes
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets-test', 'archives', 'msi')

TABLES = [
    "CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), "
    "`DefaultDir` CHAR(255) NOT NULL LOCALIZABLE PRIMARY KEY `Directory`)",
    "CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, "
    "`Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)",
    "CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL LOCALIZABLE, "
    "`FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` LONG NOT NULL PRIMARY KEY `File`)",
    "CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` LONG NOT NULL, `DiskPrompt` CHAR(64) LOCALIZABLE, "
    "`Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)",
]

ROWS = [
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('ProgramFilesFolder', 'TARGETDIR', '.')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLFOLDER', 'ProgramFilesFolder', 'WPLUSS~1|wplus Sample')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('SAME', 'INSTALLFOLDER', '.')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('DOCS', 'INSTALLFOLDER', 'Docs:SrcDocs')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('AppDataFolder', 'TARGETDIR', '.')",
    "INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('APPDATA', 'AppDataFolder', 'wplus Sample')",
    "INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('Main', '{11111111-2222-3333-4444-555555555555}', 'SAME', 0, 'app.exe')",
    "INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('Docs', '{11111111-2222-3333-4444-555555555556}', 'DOCS', 0, 'readme.txt')",
    "INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('Settings', '{11111111-2222-3333-4444-555555555557}', 'APPDATA', 0, 'settings.json')",
    "INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('Extern', '{11111111-2222-3333-4444-555555555558}', 'INSTALLFOLDER', 0, 'extern.dat')",
    # Not in sequence order: the list follows the sequence.
    "INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Version`, `Attributes`, `Sequence`) VALUES ('readme.txt', 'Docs', 'README.TXT|readme.txt', 21, '', 0, 2)",
    "INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Version`, `Attributes`, `Sequence`) VALUES ('app.exe', 'Main', 'app.exe', 1024, '1.2.3.4', 0, 1)",
    "INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('overview', 'Docs', 'UBERSI~1.TXT|Übersicht.txt', 300, 0, 3)",
    "INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('settings.json', 'Settings', 'SETTIN~1.JSO|settings.json', 18, 0, 4)",
    "INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('extern.dat', 'Extern', 'extern.dat', 70000, 8192, 5)",
    "INSERT INTO `Media` (`DiskId`, `LastSequence`, `Cabinet`) VALUES (1, 4, '#data.cab')",
    "INSERT INTO `Media` (`DiskId`, `LastSequence`, `Cabinet`) VALUES (2, 5, '')",
]

# The files in the cabinet: their keys (names in the cabinet) and sizes, in sequence order.
CABINET_FILES = [('app.exe', 1024), ('readme.txt', 21), ('overview', 300), ('settings.json', 18)]


def msi_content(name, size):
    """'<name> 0 <name> 1 ...' cut to the size: tst_archives builds the same."""
    out = b''
    i = 0
    while len(out) < size:
        out += ('%s %d ' % (name, i)).encode()
        i += 1
    return out[:size]


def lcg_bytes(seed, size):
    """Pseudo-random bytes from a fixed generator (a 32-bit LCG): tst_archives builds the same."""
    out = bytearray(size)
    state = seed & 0xFFFFFFFF
    for i in range(size):
        state = (state * 1103515245 + 12345) & 0xFFFFFFFF
        out[i] = state >> 16 & 0xFF
    return bytes(out)


def x86_like(size):
    """Bytes like machine code: E8 calls to a few targets between repeated instruction runs."""
    out = bytearray()
    runs = [lcg_bytes(seed, 40 + seed * 7) for seed in range(1, 9)]
    i = 0
    while len(out) < size:
        out += runs[i % len(runs)]
        target = (i * 977) % 4096 - 1024  # some before the start (negative), most inside
        out += b'\xe8' + (target - len(out)).to_bytes(4, 'little', signed=True)
        i += 1
    return bytes(out[:size])


def lzx_files():
    return [('code.bin', x86_like(150000)), ('noise.bin', lcg_bytes(77, 70000)), ('text.txt', msi_content('text', 40000))]


def makecab(folder, cabinet, files, compression, memory=21):
    """A cabinet of (name in the cabinet, content) by makecab.exe through a directive file."""
    lines = ['.OPTION EXPLICIT', '.Set CabinetNameTemplate=' + cabinet, '.Set DiskDirectoryTemplate=' + folder,
             '.Set CompressionType=' + compression] + (['.Set CompressionMemory=%d' % memory] if compression == 'LZX' else []) + [
             '.Set Cabinet=on', '.Set Compress=on', '.Set MaxDiskSize=0',
             '.Set RptFileName=nul', '.Set InfFileName=nul']
    for i, (name, content) in enumerate(files):
        source = os.path.join(folder, 'source%d' % i)
        with open(source, 'wb') as f:
            f.write(content)
        lines.append('"%s" "%s"' % (source, name))
    directives = os.path.join(folder, cabinet + '.ddf')
    with open(directives, 'w') as f:
        f.write('\n'.join(lines) + '\n')
    subprocess.run(['makecab.exe', '/F', directives], check=True, cwd=folder, stdout=subprocess.DEVNULL)
    with open(os.path.join(folder, cabinet), 'rb') as f:
        return f.read()


def write(name, data):
    with open(os.path.join(OUT, name), 'wb') as f:
        f.write(data)
    print('written', os.path.join(OUT, name))


def main():
    if sys.platform != 'win32':
        sys.exit('make_msi_samples.py needs Windows (msi.dll, makecab.exe)')
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        cabinet = makecab(work, 'data.cab', [(n, msi_content(n, s)) for n, s in CABINET_FILES], 'MSZIP')
        cabinet_path = os.path.join(work, 'data.cab')
        # Two files over several 32 KB blocks: matches reach into the blocks before.
        big = [('first.txt', msi_content('first', 100000)), ('second.txt', msi_content('second', 50000))]
        write('mszip.cab', makecab(work, 'mszip.cab', big, 'MSZIP'))
        write('lzx.cab', makecab(work, 'lzx.cab', big, 'LZX'))
        write('lzx15.cab', makecab(work, 'lzx15.cab', lzx_files(), 'LZX', 15))
        write('lzx18.cab', makecab(work, 'lzx18.cab', lzx_files(), 'LZX', 18))
        seven = shutil.which('7z') or r'C:\Program Files\7-Zip\7z.exe'
        if os.path.exists(seven):
            for name, content in big:
                with open(os.path.join(work, name), 'wb') as f:
                    f.write(content)
            for name, method in (('ppmd.7z', 'PPMd'), ('deflate64.7z', 'Deflate64')):
                target = os.path.join(ROOT, 'assets-test', 'archives', name)
                if os.path.exists(target):
                    os.remove(target)
                subprocess.run([seven, 'a', '-t7z', '-m0=' + method, '-mtm=off', '-mtc=off', '-mta=off', target, 'first.txt',
                                'second.txt'], check=True, cwd=work, stdout=subprocess.DEVNULL)
                print('written', target)
        else:
            print('7-Zip not found: ppmd.7z and deflate64.7z not written')
        if '--cabinets-only' in sys.argv:
            return

        msi = ctypes.windll.msi
        path = os.path.join(OUT, 'sample.msi')
        if os.path.exists(path):
            os.remove(path)
        handle = ctypes.c_ulong()
        check = lambda result, what: result == 0 or sys.exit('%s failed: %d' % (what, result))
        check(msi.MsiOpenDatabaseW(path, ctypes.c_wchar_p(3), ctypes.byref(handle)), 'MsiOpenDatabase')  # MSIDBOPEN_CREATE
        for query in TABLES + ROWS:
            view = ctypes.c_ulong()
            check(msi.MsiDatabaseOpenViewW(handle, query, ctypes.byref(view)), query)
            check(msi.MsiViewExecute(view, 0), query)
            msi.MsiCloseHandle(view)
        # The cabinet as the stream "data.cab" (Media: "#data.cab").
        view = ctypes.c_ulong()
        query = "INSERT INTO `_Streams` (`Name`, `Data`) VALUES (?, ?)"
        check(msi.MsiDatabaseOpenViewW(handle, query, ctypes.byref(view)), query)
        record = msi.MsiCreateRecord(2)
        check(msi.MsiRecordSetStringW(record, 1, 'data.cab'), 'MsiRecordSetString')
        check(msi.MsiRecordSetStreamW(record, 2, cabinet_path), 'MsiRecordSetStream')
        check(msi.MsiViewExecute(view, record), query)
        msi.MsiCloseHandle(record)
        msi.MsiCloseHandle(view)
        check(msi.MsiDatabaseCommit(handle), 'MsiDatabaseCommit')
        msi.MsiCloseHandle(handle)
        print('written', path, '(cabinet: %d bytes)' % len(cabinet))


main()
