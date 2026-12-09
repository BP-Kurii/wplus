#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <optional>
#include <vector>

namespace wplus {

// Ibm437/Ibm850/Ibm858: the DOS (OEM) code pages of the Windows console, e.g. in Batch files.
// Ebcdic*: IBM mainframe code pages, converted to UTF-8 on load like UTF-16.
enum class Encoding {
    Utf8,
    Utf16LE,
    Utf16BE,
    Utf32LE,
    Utf32BE,
    Windows1252,
    Iso8859_1,
    Iso8859_15,
    Ibm437,
    Ibm850,
    Ibm858,
    Ebcdic037,
    Ebcdic273,
    Ebcdic500,
    Ebcdic1140
};
inline bool isEbcdic(Encoding encoding)
{
    return encoding >= Encoding::Ebcdic037 && encoding <= Encoding::Ebcdic1140;
}

// An encoding plus whether the file starts with a byte order mark.
struct TextEncoding
{
    Encoding encoding = Encoding::Utf8;
    bool bom = false;

    bool operator==(const TextEncoding &) const = default;
};

// "UTF-8", "UTF-8 BOM", "UTF-16 LE BOM", "Windows-1252", ...
WPLUS_CORE_EXPORT QString encodingName(TextEncoding encoding);
// Stable keys for settings: "utf-8", "utf-8-bom", "utf-16le-bom", "windows-1252", ...
WPLUS_CORE_EXPORT QString encodingKey(TextEncoding encoding);
WPLUS_CORE_EXPORT std::optional<TextEncoding> encodingFromKey(const QString &key);
// The encodings offered in menus and settings, in display order.
WPLUS_CORE_EXPORT const std::vector<TextEncoding> &supportedEncodings();

WPLUS_CORE_EXPORT QByteArray bomBytes(TextEncoding encoding);

// Code point of a byte in a single-byte code page (0: the byte is undefined there); also EBCDIC.
WPLUS_CORE_EXPORT char32_t singleByteCodePoint(Encoding encoding, unsigned char byte);

// Byte-compatible encodings (UTF-8 and the single-byte code pages) are kept
// in the document exactly as they are on disk: every line ends with the byte
// 0x0A, so the line index and the search work unchanged. UTF-16 and UTF-32
// are converted to UTF-8 when loading and back when saving.
WPLUS_CORE_EXPORT bool isByteCompatible(Encoding encoding);
// The encoding of the bytes inside the document (UTF-8 for UTF-16/32).
WPLUS_CORE_EXPORT Encoding internalEncoding(Encoding encoding);

// Guesses the encoding from the start of a file: BOM, UTF-16 without BOM
// (every second byte zero), valid UTF-8, otherwise Windows-1252. Binary data
// (NUL bytes) is treated as UTF-8. `complete` says whether `head` is the whole
// file (then a truncated UTF-8 sequence at the end is an error). Console scripts
// (.bat, .cmd) and .nfo files may be in a DOS code page instead: "chcp 850" in the
// file, or the bytes of umlauts in OEM-850 rather than Windows-1252.
WPLUS_CORE_EXPORT TextEncoding detectEncoding(const QByteArray &head, bool complete, const QString &fileName = {});

// Encodes text for a byte-compatible encoding. Characters the encoding cannot
// represent become '?'; their number is stored in `unrepresentable`.
WPLUS_CORE_EXPORT QByteArray encodeText(const QString &text, Encoding encoding, int *unrepresentable = nullptr);

// Whole-content conversions for UTF-16/32 and EBCDIC (no BOM handling; `bytes` excludes it).
// EBCDIC maps all 256 bytes one to one, so any file goes there and back unchanged; characters
// it does not have are written as its '?' (0x6F).
// toUtf8 returns nullopt if `bytes` is not valid in `from` (then `lossy` holds a
// best-effort result with replacement characters).
WPLUS_CORE_EXPORT std::optional<QByteArray> convertToUtf8(const QByteArray &bytes, Encoding from, QByteArray *lossy = nullptr);
WPLUS_CORE_EXPORT QByteArray convertFromUtf8(const QByteArray &utf8, Encoding to);

} // namespace wplus
