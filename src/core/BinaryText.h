#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace wplus {

// Binary data written as text: Intel HEX, Motorola S-Records and Base64, as firmware
// tools, programmers and mail use them. Decoding gives the bytes from the lowest address on, gaps
// filled; encoding writes records of a chosen length from a start address.
namespace BinaryText {

enum class Kind { IntelHex, SRecord, Base64 };

// What the text looks like, from its first lines; nullopt: none of them.
WPLUS_CORE_EXPORT std::optional<Kind> detect(QByteArrayView text);
WPLUS_CORE_EXPORT QString name(Kind kind);

struct Decoded
{
    QByteArray bytes;          // from `address` on, gaps filled with the fill byte
    quint64 address = 0;       // the lowest address with data
    std::optional<quint64> start; // the start (entry) address, if the records name one
    QByteArray header;         // an S-Record file's S0 text
    qint64 records = 0;        // data records read (Base64: 0)
    qint64 gapBytes = 0;       // bytes filled between records
    QString error;             // empty: fine
    int errorLine = 0;         // 1-based, 0: none
};

// The largest span of addresses decoded into one document.
inline constexpr qint64 kMaxSpan = qint64(256) << 20;

WPLUS_CORE_EXPORT Decoded decode(Kind kind, QByteArrayView text, char fill = char(0xFF));

struct EncodeOptions
{
    quint64 address = 0;          // of the first byte
    int bytesPerRecord = 16;      // 1-255 (Intel HEX), 1-250 (S-Records)
    int addressBytes = 0;         // S-Records: 2 (S1), 3 (S2), 4 (S3); 0: the smallest that fits
    std::optional<quint64> start; // written as a start record (Intel 05, S7/S8/S9)
    QByteArray header;            // S0 text
    int lineWidth = 76;           // Base64; 0: one line
};

// The text of `bytes`; lines end with LF. Empty with `error` set when the addresses do not fit.
WPLUS_CORE_EXPORT QByteArray encode(Kind kind, QByteArrayView bytes, const EncodeOptions &options = {},
                                    QString *error = nullptr);

} // namespace BinaryText

} // namespace wplus
