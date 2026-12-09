#pragma once

#include "core/wplus_core_export.h"

#include "Encoding.h"

#include <QByteArray>
#include <QString>

#include <vector>

namespace wplus {

// One displayed element of a line. Every byte of the line belongs to exactly
// one unit, so nothing is lost: control characters and bytes that are not
// valid UTF-8 become their own units and are drawn as labelled blocks.
struct DisplayUnit
{
    enum class Kind : quint8 { Text, Tab, Control, Invalid };
    Kind kind = Kind::Text;
    quint8 byteLength = 1;
    quint8 byte = 0;          // first raw byte (used for Control / Invalid labels)
    char32_t codePoint = 0;   // Text only
    qint32 byteOffset = 0;    // offset inside the decoded line
};

// Decodes one line (without its line ending) as UTF-8.
WPLUS_CORE_EXPORT std::vector<DisplayUnit> decodeUtf8Line(const QByteArray &line);
// Decodes one line in a byte-compatible encoding (UTF-8 or a single-byte code page).
WPLUS_CORE_EXPORT std::vector<DisplayUnit> decodeLine(const QByteArray &line, Encoding encoding);

// The decoded line as a string: Text as is, tabs and control characters as
// themselves, invalid bytes as U+FFFD. `byteOffsets` (optional) receives the
// byte offset of every UTF-16 unit plus one entry for the end of the line.
WPLUS_CORE_EXPORT QString decodeToString(const QByteArray &line, Encoding encoding, std::vector<qint32> *byteOffsets = nullptr);

// Byte-level word test used for whole-word matching: ASCII letters, digits,
// '_' and all non-ASCII bytes (so umlauts don't split words). Out of range: false.
WPLUS_CORE_EXPORT bool isWordByte(const QByteArray &bytes, qsizetype index);

// "NUL", "SOH", ... "US", "DEL" for 0x00-0x1F and 0x7F.
WPLUS_CORE_EXPORT QString controlCharacterName(quint8 byte);
// "xE4" for a byte that is not valid in the current encoding.
WPLUS_CORE_EXPORT QString invalidByteLabel(quint8 byte);

} // namespace wplus
