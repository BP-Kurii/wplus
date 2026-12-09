# Binary format descriptions

w+ colors the sections of known binary files in the text and the hex view. JPEG and
EXE/DLL (with .NET metadata) are built in (C++); every other format is a JSON file in this
folder: programs (ELF, Mach-O, Java class, WebAssembly, DEX, Python bytecode), archives (ZIP
and DOCX/XLSX/JAR/APK..., GZIP, TAR, 7z, RAR, CAB, BZIP2, XZ, Zstandard), images and media
(PNG, BMP, GIF, ICO, TIFF, WebP, PSD, MP3, WAV, FLAC, OGG, MP4/MOV/HEIC, AVI, MKV/WebM, MIDI),
documents and data (PDF, SQLite, OLE/DOC/XLS/MSI, TTF/OTF/TTC, WOFF, pcap, pcapng, DER
certificates, Windows shortcuts, Unreal Engine save games), packages and disks (ar/.deb, cpio,
RPM, LZ4, QCOW2, VMDK), and more (Lua bytecode, Doom WAD, glTF binary, ICNS, Android binary
XML). You can add your own formats the
same way:

- Put a `.json` file into the folder that **Plugins → Binary Formats → Open the Folder of
  Format Descriptions** opens, and choose **Reload Format Descriptions** (or restart w+).
- A file with the same `id` as a built-in description replaces it.
- Files that cannot be read are reported in the status bar.

## A description

```json
{
  "id": "myformat",                  // unique, required
  "name": "My Format",               // shown in the status bar
  "extensions": ["myf"],             // file name suffixes
  "magic": [{"offset": 0, "hex": "4D5946"}],  // bytes that must be there (all entries)
  "byteOrder": "little",             // or "big" (default of number fields)
  "trailing": "Rest of the file",    // optional: a section for bytes after the structure
  "items": [ ... ]                   // the structure, read from the start of the file
}
```

`extensions` or `magic` (or both) are needed so files can be recognized. With magic bytes a
file is recognized by its content, whatever its name (a `.dat` or `.sav` file is whatever its
first bytes say), and a file without them is never taken for the format.

- `{"offset": 4, "anyOf": ["66747970", "6D6F6F76"]}`: one of several byte sequences.
- `{"offset": 0, "within": 1024, "text": "%PDF-"}`: anywhere in the first 1024 bytes; `text` is ASCII.
- `"when": "peek(4, 4) >= 45"`: a condition on the first bytes (an expression), e.g. to tell a Java
  class from a Mach-O universal binary (both start with CAFEBABE). Without `magic` the condition
  alone recognizes a file, but weaker than a matching extension (Unity assets, BSON). In `when`,
  `size` is the number of bytes looked at (64 KB at most), not the file size.

## Items

- **Field** `{"field": "Width", "type": "u32", "id": "width", "enum": {"1": "PCM"}}`
  - Types: `u8 u16 u24 u32 u64 i8 i16 i32 i64 f32 f64`, with `be`/`le` to override the byte
    order (`u16be`); `uvar[N]` (an unsigned number of N bytes, N from an expression); `char[N]`
    (ASCII), `utf8[N]`, `bytes[N]`, `utf16[N]` (N characters), `cstring` / `cstring16` (up to
    and including the NUL), `pstring` / `pstring16` / `lstring32` (a 1, 2 or 4 byte length and
    the text), `ufstring` (Unreal Engine FString; when its length does not end on its only NUL,
    the first NUL decides, so a broken save does not throw reading out of step), `octal[N]` (a
    number written in octal, TAR), `guid`, `uleb128` / `sleb128` (WebAssembly, DEX), `zigzag`
    (Avro, protobuf sint), `vlq` (MIDI), `vint` / `ebmlid` (Matroska), `asn1len` (DER lengths).
  - `show`: `hex`, `unix`, `filetime`, `dostime`, `mac` (seconds since 1904), `fourcc` for
    numbers; `ipv4`, `ipv6`, `ether`, `oid` for bytes (an OID's `enum` names it, e.g.
    `{"2.5.4.3": "commonName"}`).
  - `count`: an array (`{"field": "Palette", "type": "u8", "count": 16}`).
  - `id`: a name for the value, used in expressions, switches and names. Without it the
    field's name can be used.
  - `enum`: meanings of values: keys in decimal or `0x..` for numbers, the text for `char`
    fields (`{"TIT2": "TIT2 (title)"}`). Names with `{id}` show the meaning when there is one.
- **Section** `{"section": "Header", "category": "header", "size": "length", "offset": "dataOffset", "rest": "Data", "items": [...]}`
  - `end`: an absolute end instead of `size`. `return`: after a section at an `offset`, reading
    goes on where it was (tables at offsets: ELF, TIFF, TrueType). `root`: such a section is
    shown on the top level, not inside the current one. `bigEndian`: an expression that sets
    the byte order of the section's fields (ELF, TIFF, pcap).
  - `category`: `signature`, `header`, `metadata`, `index`, `data`, `text`, `padding`, `other`
    (the color). Without it a section takes its parent's.
  - `size`: the section's length; it may use fields of the section itself. `offset`: an
    absolute position to jump to. `rest`: a field name for the bytes the items leave unread.
  - The name can hold field values: `"{type} chunk"`.
  - `categoryBy`: `{"id": "type", "map": {"IDAT": "data"}, "default": "other"}` picks the
    color by a field's value.
- **Repeat** `{"repeat": "toEnd", "section": "...", ...}`: a section again and again, until the
  end of its parent (or a count: `"repeat": "entries"`). `align`: start each one at a multiple.
  `while`: a condition checked before each one, `until` after each one. Without `section` the
  `items` are repeated without a section of their own. `index` is the number of the current one.
- **Types** `"types": {"box": {"section": "{type} box", ...}}` at the top of the description and
  `{"use": "box"}` (with keys of its own on top, e.g. `"offset"`): a structure used in several
  places or inside itself (MP4 boxes, EBML elements, ASN.1, Unreal properties).
  Ids are shared by the whole description; `"local": ["structName", "count"]` on a type (or any
  item) gives the listed ids their values from before again when it ends, so a part used inside
  itself does not change what the enclosing part goes on reading with (`gvas.json`). Leave out
  ids the enclosing part should see (e.g. an end marker for `until`). `index` (the count of a
  repeat) is always restored after a nested repeat.
- **Read** `{"read": "name", "type": "cstring", "at": "strtab + nameIndex"}`: a value from another
  place (a string table) for names and expressions, without a region of its own.
- **Switch** `{"switch": "type", "cases": {"IHDR": [...], "T*": [...], "default": [...]}}`: items
  by a field's value; a key ending in `*` matches every value that starts with it.
- **If** `{"if": "flags & 128", "items": [...], "else": [...]}`: items when the expression is not 0.
- **Let** `{"let": "bitrate", "value": "(header >> 12) & 15", "map": {"9": 128000}, "default": 0}`:
  a computed value (optionally looked up in `map`; a text in `map` gives a name) for later
  expressions and names.
- **Inspect** `{"inspect": [["Type", "{propertyType}"], ["PropertyName", "{propertyName}"]]}`: rows
  for the hex view's data inspector while the caret is in the enclosing section (made at the
  section's end, like its name; several items add up). The innermost section with rows shows
  them (`gvas.json`). The description's `byteOrder` is the inspector's automatic byte order.
- **Rename** `{"rename": "Local file: {fileName}"}`: the name of the enclosing section, once
  the fields that tell what it is have been read (the name is made at the section's end).

A file is analyzed in pieces of at most 200000 parts (sections and fields). What lies
beyond is shown as "Not analyzed yet (more than 200000 parts; analyzed when you go there)": when
the hex or text view shows that place, w+ analyzes the piece starting there (the part before it
is then a marker of its own). Fields with `"hidden": true` are read (their ids work) but are no
parts of their own: use it for counts and other values that only steer reading.

- `"opaque": true` on a section with a `size`: when the section ends before the analyzed piece
  (or does not hold the offset w+ looks for), its items are not read at all and reading jumps to
  its end. Use it for large self-contained parts (`gvas.json`: property values, array elements).
- Ids must not be the reserved expression words `size`, `here`, `rest` and `end`.

## Text of a different length

The data inspector can write text of a new length into `ufstring`, `cstring`, `cstring16`,
`pstring`, `pstring16` and `lstring32` fields. The length prefix and every size field of the
enclosing sections are adjusted, as long as each such `size` is a plain field id (or an id plus
or minus a number) whose field holds the size; otherwise the change is refused. `ufstring` texts
are written as single bytes when they are ASCII, else as UTF-16.

## Game profiles (names per game)

A format used by many programs (Unreal Engine save games) can take names and structures from
profiles: JSON files in `<data>/binary-formats/profiles/<format id>/`.

```json
{
  "name": "My Game",
  "match": {"saveGameClass": "/Script/MyGame.*SaveGame*"},
  "labels": {"Inventory.Ammo": "Ammunition", "Health": "Health"},
  "structs": {"PlayerStats": [{"field": "Level", "type": "i32"}, {"field": "Name", "type": "ufstring"}]}
}
```

- `match`: ids and wildcards (`*`, `?`, case ignored); a profile applies when all match. The
  description names the ids profiles may use: `"profileMatch": ["saveGameClass"]` at its top.
- `labels`: names for sections with `"labelBy": "<id>"` (e.g. the property name), by path
  (names joined with `.`) or by the bare value. Such a section is shown as "Ammunition ·
  Inventory.Ammo" and its inspector rows start with "Label".
- Other objects are tables for switches with `"profile": "<table>"`: a profile's case (items
  as in a description) wins over the switch's own cases (`gvas.json`: `structs` by struct name).
- **Name This Value for the Game...** in the context menu writes a label into the matching
  profile (or a new one for the save game's class) and reloads the descriptions.

## Expressions

Numbers (`16`, `0x10`), field ids, `here` (the current offset), `rest` (bytes left in the
current section), `end` (where the current section ends), `size` (the file size), and
functions: `peek(offset, n)` (n bytes, big endian), `peekle(offset, n)`, `peekn(offset, n)` (in
the section's byte order), `find('text', from[, to])` and `find(x'504B0708', from)` (the
offset of bytes, or -1), `findLast('startxref'[, before])`, `num(offset)` (a decimal number
written there), `hexnum(offset, n)` (a number written in n hex digits, cpio), `sum(offset, n)` (the bytes added up), `min(a, b)`, `max(a, b)`. Operators like
in C: `+ - * / %`, `<< >>`, `< > <= >=`, `== !=`, `& ^ |`, `&& ||`, `! ~` and `a ? b : c`,
e.g. `"pixelOffset - here"`, `"3 * (2 << (flags & 7))"` or `"peek(size - 128, 3) == 0x544147"`.

A section's `size` should be known before its items are read when they repeat to its end;
compute it first with `let` and `peek` if it comes from a field inside it (see `mp3.json`).

Names: `{id}` shows a value; a code with a meaning shows both ("ftyp (file type) box"), a number
its meaning. Names and `categoryBy` use the values the section read itself, also when nested
sections read the same ids later.

See `png.json`, `zip.json`, `mp3.json`, `isobmff.json` (MP4), `elf.json`, `der.json` and
`gvas.json` for complete examples.

Limits: at most 200 000 regions per analyzed piece and about one item per byte of the file (at least 20 000), so a
description that misreads foreign data stops quickly; nesting up to 160 levels. Expressions are
compiled once per analysis.
