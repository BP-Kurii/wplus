[w+ manual](README.md) › [Areas of use](use-cases.md) › Reverse engineering

# Reverse engineering

Understanding a program or an unknown file format, changing a value in a save game, patching a byte: w+ has the tools of a hex editor and a small disassembler next to the text editor.

## A program

1. Open the EXE, DLL, ELF or Mach-O file. It opens in the hex view with its headers, sections, imports, exports and resources colored and named; the status bar names the part at the cursor.
2. **View › Tool Windows › Data Inspector** shows the structure as a tree; a click selects the bytes.
3. **Search › Go To** (`Ctrl+G`) accepts file offsets, virtual addresses and RVAs.
4. **View › Tool Windows › Disassembly** disassembles x86 and x64 code (also SSE/AVX), with the names of imports and exports. **View › Labels and Structures › Load Labels** adds names from IDA, Ghidra or linker map files.
5. **Strings** lists the texts with their addresses; a double click goes there.

## An unknown file format

- **View › Labels and Structures › Apply Structure / Template** lays C structures or 010 Editor templates (`.bt`) over the bytes at an offset: every field named, colored and in the inspector.
- Your own format descriptions in JSON are recognized like the built-in ones (**Plugins › Binary Formats › Open the Folder of Format Descriptions**).
- The **entropy bar** and the **Histogram** show compressed or encrypted parts.
- **Search › Find Values** finds a known value (your score, your gold) as 8- to 64-bit integer or float, in either byte order; search for the new value after it changed and keep the offsets that appear both times.
- **Search › Find Values / Structure Path** queries the parts of a recognized format with XPath (`//section[@name='.text']`).

## Changing bytes

- In the hex view, type over bytes (`Insert` switches to inserting); every change can be undone.
- **Edit › Byte Operations** applies XOR, add, subtract, rotate, swap byte order ... to a selection.
- **View › Tool Windows › Patches** lists every changed byte against the file on disk; export them as an IDA `.dif` or an IPS patch, or import one.
- **File › Import / Export** Intel HEX, S-Record and Base64 for firmware.
- **Parallel › Compare Bytes** shows what differs between two versions of a program.

## Calculating

**Tools › Calculator** is a programmer's calculator: hex, binary, casts, and functions that read from the current file (`ReadUInt(0x3C)` is the PE header's offset). `F8` sends the selection to it.

See [Hex view and binary files](hex-and-binary.md) for every tool.
