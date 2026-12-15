[w+ manual](README.md) › Hex view and binary files

# Hex view and binary files

**View › Hex View** (`Ctrl+Shift+H`) shows any file as bytes: offset, hex and text columns. Binary files open in it by themselves. **View › Text and Hex Side by Side** shows both views of the same document; the cursor follows in both. The hex view reads only the bytes on screen, so it is as fast for a 20 GB disk image as for a small file. `Insert` switches between overwriting and inserting bytes; every change can be undone and is saved byte for byte.

![An ELF program in the hex view: its parts in colors, the data inspector on the right](images/hex.png)

## What a file contains

- **Binary formats**: the parts of about 90 formats are colored and named: programs (EXE/DLL with resources and .NET, ELF, Mach-O, Java classes, WebAssembly), archives, images, audio and video, PDF, SQLite, fonts, Windows files (registry hives, event logs, dumps, shortcuts) and game files. The status bar names the part at the cursor. Formats are described in JSON; your own descriptions go into the folder that **Plugins › Binary Formats › Open the Folder of Format Descriptions** opens ([the language](https://github.com/BP-Kurii/wplus/blob/main/src/plugins/binary/formats/README.md)).
- **View › Tool Windows › Data Inspector**: the value at the cursor as integers, floats, text, times and GUID in either byte order, editable; below it the whole structure of the format as a tree. A click on a field selects its bytes.
- **View › Labels and Structures › Apply Structure / Template**: C declarations or 010 Editor templates (`.bt`) applied at an offset, as further colored layers.
- **Search › Find Values / Structure Path**: numbers by value or range (`42`, `0x2A`, `10..20`, `3.14 +- 0.01`), aligned or not; or an XPath/JSONPath over the parts of the format.
- **Search › Go To** (`Ctrl+G`): offsets, and virtual addresses or RVAs of programs.

## Reverse engineering

- **View › Tool Windows › Strings**: ASCII and UTF-16 strings with their offsets and addresses.
- **View › Tool Windows › Disassembly**: an x86/x64 disassembler (also SSE/AVX), with the names of exports and imports; **Load Labels** reads IDA/Ghidra/linker maps.
- The entropy bar beside the hex view shows packed or encrypted regions at a glance; **View › Tool Windows › Histogram** counts every byte value.
- **Search › YARA Rules**: rules of a `.yar` file (a subset of YARA) run over the document, matches highlighted.
- **Edit › Byte Operations**: XOR, add, rotate, swap ... over a selection; **Tools › Checksums** with MD5, SHA, CRC, imphash, ssdeep, TLSH and more.
- **View › Tool Windows › Patches**: the bytes changed against the file on disk; export and import as IDA `.dif` or IPS patch.
- **File › Import / Export** Intel HEX, S-Record and Base64.

## Archives

**View › Tool Windows › Archive Contents** lists the files of ZIP, 7z, RAR, CAB, MSI, ISO/UDF, TAR, ARJ, LZH, GZIP, XZ, BZIP2, Zstandard and LZ4 archives, also inside programs (self-extracting archives and installers). Files can be opened read-only in a tab, extracted and inspected. w+ unpacks with its own decoders; for what it cannot unpack (RAR compression, for example) it uses installed programs such as 7-Zip or UnRAR if they are there.

NSIS installers (also NSISBI) list their files with the folders they are installed to (`$INSTDIR/...`, `$APPDATA/...`) and an entry **[NSIS].nsi**: the installer's script, decompiled. The original `.nsi` is not inside the installer, only the compiled instructions; w+ turns them back into NSIS source with sections, functions (`.onInit` and the other callbacks by name), registry and file operations, calls, labels and jumps. Comments, defines and macros are lost, variables and labels are numbered (`$var0`, `label_12`), and the uninstaller's own script is not shown. Open it to see what an installer does before running it.
