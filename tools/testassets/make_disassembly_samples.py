"""Writes small programs for View > Disassembly.

assets-test/disassembly/calls32.exe (PE32) and calls64.dll (PE32+) have code in .text that calls
an imported function through the import address table, calls an exported function and refers to
a string in .rdata; symbols.elf (ELF64) has a symbol table with two functions. They are not meant
to run. Usage: python -I tools/testassets/make_disassembly_samples.py
"""
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "assets-test", "disassembly")

FILE_ALIGN, SECTION_ALIGN = 0x200, 0x1000
TEXT_RVA, RDATA_RVA, IDATA_RVA = 0x1000, 0x2000, 0x3000
IMPORTS = [("KERNEL32.dll", ["CreateFileW", "ExitProcess"])]
STRING = b"Hello, disassembly\0"


def align(n, a):
    return (n + a - 1) // a * a


def import_section(pe64):
    """The .idata section: descriptors, lookup tables, address tables, names; returns the
    bytes, the descriptors' size and the RVA of each function's address table slot."""
    thunk = 8 if pe64 else 4
    blob = bytearray(20 * (len(IMPORTS) + 1))
    lookup_at, address_at = [], []
    for _, functions in IMPORTS:
        lookup_at.append(len(blob))
        blob += bytes(thunk * (len(functions) + 1))
    for _, functions in IMPORTS:
        address_at.append(len(blob))
        blob += bytes(thunk * (len(functions) + 1))
    slots = {}
    for index, (library, functions) in enumerate(IMPORTS):
        name_at = len(blob)
        blob += library.encode() + b"\0"
        for k, function in enumerate(functions):
            if len(blob) % 2:
                blob += b"\0"
            value = IDATA_RVA + len(blob)
            blob += struct.pack("<H", k) + function.encode() + b"\0"
            fmt = "<Q" if pe64 else "<I"
            struct.pack_into(fmt, blob, lookup_at[index] + k * thunk, value)
            struct.pack_into(fmt, blob, address_at[index] + k * thunk, value)
            slots[function] = IDATA_RVA + address_at[index] + k * thunk
        struct.pack_into("<IIIII", blob, index * 20, IDATA_RVA + lookup_at[index], 0, 0, IDATA_RVA + name_at,
                         IDATA_RVA + address_at[index])
    return bytes(blob), 20 * (len(IMPORTS) + 1), slots


def export_directory(dll_name, function_name, function_rva, at_rva):
    """An export directory with one function, placed at `at_rva`."""
    names_at = at_rva + 40
    functions_at = names_at + 4
    ordinals_at = functions_at + 4
    strings_at = ordinals_at + 4
    dll_at = strings_at
    function_at = dll_at + len(dll_name) + 1
    blob = struct.pack("<IIHHIIIIIII", 0, 0, 0, 0, dll_at, 1, 1, 1, functions_at, names_at, ordinals_at)
    blob += struct.pack("<I", function_at) + struct.pack("<I", function_rva) + struct.pack("<HH", 0, 0)
    blob += dll_name.encode() + b"\0" + function_name.encode() + b"\0"
    return blob


HELPER32, HELPER64 = 0x30, 0x20  # where the exported function starts in .text


def code32(base, slots, string_va):
    helper = base + TEXT_RVA + HELPER32
    code = bytearray()
    code += b"\x55\x89\xe5"                                          # push ebp; mov ebp, esp
    code += b"\x68" + struct.pack("<I", string_va)                   # push offset string
    here = base + TEXT_RVA + len(code)
    code += b"\xe8" + struct.pack("<i", helper - (here + 5))         # call helper
    code += b"\xff\x15" + struct.pack("<I", base + slots["CreateFileW"])  # call [CreateFileW]
    code += b"\x85\xc0\x74\x02\xeb\xfe"                              # test eax, eax; je +2; jmp $
    code += b"\x6a\x00\xff\x15" + struct.pack("<I", base + slots["ExitProcess"])  # push 0; call [ExitProcess]
    assert len(code) <= HELPER32
    code += b"\xcc" * (HELPER32 - len(code))
    code += b"\x31\xc0\xc3"                                          # helper: xor eax, eax; ret
    return bytes(code)


def code64(base, slots, string_va):
    helper = base + TEXT_RVA + HELPER64
    code = bytearray()
    code += b"\x48\x83\xec\x28"                                      # sub rsp, 0x28
    here = base + TEXT_RVA + len(code)
    code += b"\x48\x8d\x0d" + struct.pack("<i", string_va - (here + 7))  # lea rcx, [rip+string]
    here = base + TEXT_RVA + len(code)
    code += b"\xff\x15" + struct.pack("<i", base + slots["CreateFileW"] - (here + 6))  # call [rip+CreateFileW]
    here = base + TEXT_RVA + len(code)
    code += b"\xe8" + struct.pack("<i", helper - (here + 5))         # call helper
    code += b"\x48\x83\xc4\x28\xc3"                                  # add rsp, 0x28; ret
    assert len(code) <= HELPER64
    code += b"\xcc" * (HELPER64 - len(code))
    code += b"\xb8\x01\x00\x00\x00\xc3"                              # helper: mov eax, 1; ret
    return bytes(code)


def pe(pe64):
    base = 0x180000000 if pe64 else 0x400000
    idata, idata_size, slots = import_section(pe64)
    string_va = base + RDATA_RVA
    code = (code64 if pe64 else code32)(base, slots, string_va)
    exports = export_directory("calls64.dll" if pe64 else "calls32.exe", "DoWork" if pe64 else "Helper",
                               TEXT_RVA + (HELPER64 if pe64 else HELPER32), RDATA_RVA + 0x40)
    rdata = STRING + bytes(0x40 - len(STRING)) + exports
    sections = [(b".text", code, TEXT_RVA, 0x60000020), (b".rdata", rdata, RDATA_RVA, 0x40000040),
                (b".idata", idata, IDATA_RVA, 0xC0000040)]

    lfanew = 0x80
    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, lfanew)
    optional_size = 0xF0 if pe64 else 0xE0
    coff = struct.pack("<HHIIIHH", 0x8664 if pe64 else 0x14C, len(sections), 0x5F000000, 0, 0, optional_size,
                       0x2022 if pe64 else 0x0102)
    size_of_image = IDATA_RVA + SECTION_ALIGN
    code_size = align(len(code), FILE_ALIGN)
    if pe64:
        optional = struct.pack("<HBBIIIIIQIIHHHHHHIIIIHHQQQQII", 0x20B, 14, 0, code_size, 0, 0, TEXT_RVA, TEXT_RVA,
                               base, SECTION_ALIGN, FILE_ALIGN, 6, 0, 0, 0, 6, 0, 0,
                               size_of_image, FILE_ALIGN, 0, 3, 0x160, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    else:
        optional = struct.pack("<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII", 0x10B, 14, 0, code_size, 0, 0, TEXT_RVA, TEXT_RVA,
                               RDATA_RVA, base, SECTION_ALIGN, FILE_ALIGN, 6, 0, 0, 0, 6, 0, 0,
                               size_of_image, FILE_ALIGN, 0, 3, 0x8140, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    directories = bytearray(16 * 8)
    struct.pack_into("<II", directories, 0, RDATA_RVA + 0x40, len(exports))
    struct.pack_into("<II", directories, 8, IDATA_RVA, idata_size)
    optional += bytes(directories)
    assert len(optional) == optional_size
    table = b""
    raw_at = FILE_ALIGN
    bodies = b""
    for name, body, rva, flags in sections:
        raw = align(len(body), FILE_ALIGN)
        table += struct.pack("<8sIIIIIIHHI", name, len(body), rva, raw, raw_at, 0, 0, 0, 0, flags)
        bodies += body + bytes(raw - len(body))
        raw_at += raw
    headers = bytes(dos) + b"PE\0\0" + coff + optional + table
    headers += bytes(FILE_ALIGN - len(headers))
    return headers + bodies


def elf():
    """An ELF64 executable: one PT_LOAD segment, .text with two functions and a symbol table."""
    vaddr = 0x400000
    text_at = 0x100
    func = vaddr + text_at + 0x10
    start = vaddr + text_at
    text = bytearray()
    text += b"\xe8" + struct.pack("<i", func - (start + 5))  # call func
    text += b"\x31\xff\xb8\x3c\x00\x00\x00\x0f\x05"           # xor edi, edi; mov eax, 60; syscall
    text += b"\xcc" * (0x10 - len(text))
    text += b"\x31\xc0\xc3"                                   # func: xor eax, eax; ret
    strtab = b"\0func\0_start\0"
    shstrtab = b"\0.text\0.symtab\0.strtab\0.shstrtab\0"
    symbols = bytes(24)
    symbols += struct.pack("<IBBHQQ", 1, (0 << 4) | 2, 0, 1, func, 3)    # local FUNC func
    symbols += struct.pack("<IBBHQQ", 6, (1 << 4) | 2, 0, 1, start, 14)  # global FUNC _start
    body = bytearray(text_at) + text
    symtab_at = align(len(body), 8)
    body += bytes(symtab_at - len(body)) + symbols
    strtab_at = len(body)
    body += strtab
    shstrtab_at = len(body)
    body += shstrtab
    shoff = align(len(body), 8)
    body += bytes(shoff - len(body))
    sections = [
        bytes(64),
        struct.pack("<IIQQQQIIQQ", 1, 1, 6, start, text_at, len(text), 0, 0, 16, 0),            # .text
        struct.pack("<IIQQQQIIQQ", 7, 2, 0, 0, symtab_at, len(symbols), 3, 2, 8, 24),           # .symtab
        struct.pack("<IIQQQQIIQQ", 15, 3, 0, 0, strtab_at, len(strtab), 0, 0, 1, 0),            # .strtab
        struct.pack("<IIQQQQIIQQ", 23, 3, 0, 0, shstrtab_at, len(shstrtab), 0, 0, 1, 0),        # .shstrtab
    ]
    body += b"".join(sections)
    header = b"\x7fELF" + bytes([2, 1, 1, 0]) + bytes(8)
    header += struct.pack("<HHIQQQIHHHHHH", 2, 62, 1, start, 64, shoff, 0, 64, 56, 1, 64, len(sections), 4)
    phdr = struct.pack("<IIQQQQQQ", 1, 5, 0, vaddr, vaddr, len(body), len(body), 0x1000)
    body[0:64 + 56] = header + phdr
    return bytes(body)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, data in (("calls32.exe", pe(False)), ("calls64.dll", pe(True)), ("symbols.elf", elf())):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(data)
        print("wrote", name)


if __name__ == "__main__":
    main()
