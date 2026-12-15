[w+ manual](README.md) › [Areas of use](use-cases.md) › Forensics and incident response

# Forensics and incident response

Evidence must not change while you look at it, and suspicious files must not be able to do anything. w+ opens files in shared mode, reads huge images without loading them, and never runs anything from a file.

## Look without changing

- **Edit › Read-Only** protects a document; files above 256 MB open read-only by themselves. Saving never happens on its own.
- **Tools › Checksums** gives MD5, SHA-1, SHA-256 and more of a file before and after your work; **Compare Checksum** checks a known value.
- Notes (`Ctrl+Alt+M`) and markers (`Ctrl+Alt+K`) document findings beside the text; they are kept in separate `.notes.wplus` and `.marker.wplus` files, never in the evidence.
- In [offline mode](online-and-offline.md) w+ makes no network connection by itself. Files are treated as hostile in any mode: no program from a file's configuration is started, no other computer is contacted.

## What is in a file

- The type is recognized by **content**, not by the name: a `.jpg` that is a program opens as a program. **View › Hex View** (`Ctrl+Shift+H`) shows the bytes with the parts of about 90 formats colored: programs, archives, images, documents, **registry hives, event logs (EVTX), minidumps, shortcuts (LNK), Prefetch files, network captures (PCAP)**, SQLite databases, disk images (VHD, VMDK, QCOW2, ISO).
- **View › Tool Windows › Data Inspector** decodes the value at the cursor: integers, floats, and **times** (Unix, Windows FILETIME, MS-DOS) in both byte orders.
- **View › Tool Windows › Strings** lists readable ASCII and UTF-16 strings with their offsets: URLs, paths, commands.
- The **entropy bar** beside the hex view shows encrypted or packed regions; **Histogram** counts the byte values.
- **Archive Contents** lists the files inside archives, installers and documents without unpacking them to disk; single files open read-only. For NSIS installers the decompiled script (**[NSIS].nsi**) shows what the installer writes, which registry keys it sets and which programs it starts ([Hex and binary files](hex-and-binary.md)).

## Searching

- **Search › YARA Rules** runs YARA rules (a large subset) over the document and highlights what matches.
- **Search › Find Values** finds numbers by value or range (`0x5A4D`, `1000..2000`, a float with a tolerance).
- **Find** in extended mode finds bytes (`\x4D\x5A`), regular expressions find patterns (IP addresses, mail addresses).
- **Tools › XOR, ROT, Base64 Alphabet** decodes obfuscated strings and guesses the key.
- **Tools › Checksums** also computes **imphash, ssdeep and TLSH** to find related malware samples.

## Logs and timelines

Event logs exported as text, web server and firewall logs: the **Log Filter** shows only errors or lines with an IP address, **Log Statistics** groups the same message with first and last time, see [Logs and operations](logs-and-operations.md).

## Comparing

**Parallel › Compare Bytes (Hex)** compares two binary files byte by byte; **Find Inserted and Removed Bytes** aligns them even when data was inserted. **File › Compare Folders** finds changed and added files between two copies of a folder.
