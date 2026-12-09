#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include "core/Encoding.h"

#include <atomic>
#include <optional>
#include <vector>

namespace wplus {

class PieceTable;

// Byte-level helpers for the hex view: the data inspector's values, offsets
// typed by the user, and bytes as text for the clipboard.

enum class ByteOrder { Little, Big };

// What the data inspector shows, in this order.
enum class InspectorType {
    Int8,
    UInt8,
    Int16,
    UInt16,
    Int32,
    UInt32,
    Int64,
    UInt64,
    Float32,
    Float64,
    Binary,      // the bits of the first byte
    Ascii,       // the first byte as a character
    Utf8,        // the UTF-8 character starting here
    Utf16,       // the UTF-16 character (in the byte order)
    UnixTime32,  // seconds since 1970 (UTC)
    UnixTime64,
    FileTime,    // Windows FILETIME: 100 ns since 1601 (UTC)
    DosDateTime, // MS-DOS date and time (FAT, ZIP): time word, then date word
    Guid,        // 16 bytes, Windows layout (the first three fields in the byte order)
};

struct InspectedValue
{
    InspectorType type;
    int size = 0;                 // bytes the value uses
    std::optional<QString> value; // nullopt: not enough bytes or not valid
};

// The values of the bytes at the caret (`bytes` starts there; 16 are enough for all).
WPLUS_CORE_EXPORT std::vector<InspectedValue> inspectBytes(QByteArrayView bytes, ByteOrder order);

// A value typed by the user as the bytes of a number type (Int8 ... UInt64, Float32,
// Float64) in the byte order; nullopt if the text is no such number or out of range.
// Decimal or 0x hex for integers; "." or "," as decimal separator.
WPLUS_CORE_EXPORT std::optional<QByteArray> encodeValue(InspectorType type, const QString &text, ByteOrder order);
// The size of a number type (0 for the others).
WPLUS_CORE_EXPORT int numberSize(InspectorType type);

// "4A 50 FF" (upper case unless `upper` is false; no separator if it is null).
WPLUS_CORE_EXPORT QString hexString(QByteArrayView bytes, bool upper = true, QChar separator = QLatin1Char(' '));
// "{ 0x4A, 0x50, 0xFF }" with 16 values per line.
WPLUS_CORE_EXPORT QString cArray(QByteArrayView bytes);
// Bytes from hex text ("4A 50 ff", "4a50ff", "0x4A,0x50"); nullopt if it is not hex.
WPLUS_CORE_EXPORT std::optional<QByteArray> bytesFromHex(const QString &text);

// Characters (code points) for "Go To". `encoding` is the in-memory encoding:
// in UTF-8 every byte that is not a continuation byte starts a character, in single-byte
// code pages every byte is one.
WPLUS_CORE_EXPORT qint64 countCharacters(QByteArrayView bytes, Encoding encoding);
// The number of characters of a text (up to byte offset `end`, -1: all of it); -1 if
// `cancelled` became true. Reads the text block by block.
WPLUS_CORE_EXPORT qint64 countCharacters(const PieceTable &text, Encoding encoding,
                                         const std::atomic_bool *cancelled = nullptr, qint64 end = -1);
// The byte offset where character `index` (0-based) starts; the text's size if it has fewer.
WPLUS_CORE_EXPORT qint64 offsetOfCharacter(const PieceTable &text, Encoding encoding, qint64 index);

// A file is binary if its start holds a NUL byte (UTF-16/32 text is detected before).
WPLUS_CORE_EXPORT bool looksBinary(QByteArrayView head);

// An offset typed by the user: "0x1F", "1Fh", "$1F" (hex), "31" (decimal), "+16" / "-0x10"
// (relative to `current`). nullopt if it cannot be read.
WPLUS_CORE_EXPORT std::optional<qint64> parseOffset(const QString &text, qint64 current);

} // namespace wplus
