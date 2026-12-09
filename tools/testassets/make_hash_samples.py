"""Writes small Windows programs for the analysis hashes of Tools > Checksums.

assets-test/hashes/imports32.exe (PE32) and imports64.dll (PE32+) have a Rich header and an
import table with functions imported by name and by ordinal (ws2_32, oleaut32 and an unknown
library), so imphash and the Rich header hash have something to work on. They are not meant
to run. Usage: python -I tools/testassets/make_hash_samples.py
"""
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "assets-test", "hashes")

IMPORTS = [
    ("KERNEL32.dll", ["CreateFileW", "ReadFile", "CloseHandle"]),
    ("WS2_32.dll", [23, 115]),            # socket, WSAStartup by ordinal
    ("OLEAUT32.dll", [2, "VariantInit"]),  # SysAllocString by ordinal
    ("Custom.OCX", ["Start"]),
    ("unknown.sys", [7]),                  # no name known: "ord7"
]


def rich_header(key):
    entries = [(0x0104_6B74, 1), (0x0103_6B74, 12), (0x0105_6B74, 3), (0x0102_6B74, 1)]
    words = [0x536E6144, 0, 0, 0]  # "DanS" and three zero words
    for compid, count in entries:
        words += [compid, count]
    data = b"".join(struct.pack("<I", w ^ key) for w in words)
    return data + b"Rich" + struct.pack("<I", key)


def import_section(base, pe64):
    """The .idata section at RVA `base`: descriptors, lookup tables, names."""
    thunk = 8 if pe64 else 4
    flag = 1 << 63 if pe64 else 1 << 31
    descriptors = 20 * (len(IMPORTS) + 1)
    blob = bytearray(descriptors)
    # lookup tables and address tables (both with the same entries)
    lookup_at = []
    for _, functions in IMPORTS:
        lookup_at.append(len(blob))
        blob += bytes(thunk * (len(functions) + 1))
    address_at = []
    for _, functions in IMPORTS:
        address_at.append(len(blob))
        blob += bytes(thunk * (len(functions) + 1))
    for index, (library, functions) in enumerate(IMPORTS):
        name_at = len(blob)
        blob += library.encode() + b"\0"
        if len(blob) % 2:
            blob += b"\0"
        for k, function in enumerate(functions):
            if isinstance(function, int):
                value = flag | function
            else:
                if len(blob) % 2:
                    blob += b"\0"
                value = base + len(blob)
                blob += struct.pack("<H", k) + function.encode() + b"\0"
            fmt = "<Q" if pe64 else "<I"
            struct.pack_into(fmt, blob, lookup_at[index] + k * thunk, value)
            struct.pack_into(fmt, blob, address_at[index] + k * thunk, value)
        struct.pack_into("<IIIII", blob, index * 20, base + lookup_at[index], 0, 0, base + name_at, base + address_at[index])
    return bytes(blob), descriptors


def program(pe64, key):
    file_alignment, section_alignment = 0x200, 0x1000
    rich = rich_header(key)
    lfanew = 0x80 + len(rich)
    lfanew = (lfanew + 7) // 8 * 8
    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, lfanew)
    stub = b"This program cannot be run in DOS mode.\r\r\n$"
    dos[0x4E:0x4E + len(stub)] = stub
    dos[0x80:0x80 + len(rich)] = rich

    section_rva = section_alignment
    idata, idata_size = import_section(section_rva, pe64)
    raw_size = (len(idata) + file_alignment - 1) // file_alignment * file_alignment
    optional_size = 0xF0 if pe64 else 0xE0
    coff = struct.pack("<HHIIIHH", 0x8664 if pe64 else 0x14C, 1, 0x5F000000, 0, 0, optional_size,
                       0x2022 if pe64 else 0x0102)
    size_of_image = section_rva + section_alignment
    if pe64:
        optional = struct.pack("<HBBIIIIIQIIHHHHHHIIIIHHQQQQII", 0x20B, 14, 0, raw_size, 0, 0, 0, section_rva,
                               0x180000000, section_alignment, file_alignment, 6, 0, 0, 0, 6, 0, 0,
                               size_of_image, file_alignment, 0, 3, 0x160, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    else:
        optional = struct.pack("<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII", 0x10B, 14, 0, raw_size, 0, 0, 0, section_rva, 0,
                               0x400000, section_alignment, file_alignment, 6, 0, 0, 0, 6, 0, 0,
                               size_of_image, file_alignment, 0, 3, 0x8140, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    directories = bytearray(16 * 8)
    struct.pack_into("<II", directories, 8, section_rva, idata_size)
    optional += bytes(directories)
    assert len(optional) == optional_size
    section = struct.pack("<8sIIIIIIHHI", b".idata", len(idata), section_rva, raw_size, file_alignment, 0, 0, 0, 0,
                          0xC0000040)
    headers = bytes(dos) + b"PE\0\0" + coff + optional + section
    headers += bytes(file_alignment - len(headers))
    return headers + idata + bytes(raw_size - len(idata))


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, pe64, key in (("imports32.exe", False, 0x1A2B3C4D), ("imports64.dll", True, 0x9E8D7C6B)):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(program(pe64, key))
        print("wrote", name)


if __name__ == "__main__":
    main()
