#include "LineDecoder.h"

namespace wplus {

std::vector<DisplayUnit> decodeUtf8Line(const QByteArray &line)
{
    std::vector<DisplayUnit> units;
    units.reserve(size_t(line.size()));
    const auto *data = reinterpret_cast<const unsigned char *>(line.constData());
    const qint32 size = qint32(line.size());

    qint32 i = 0;
    while (i < size) {
        const unsigned char lead = data[i];
        DisplayUnit unit;
        unit.byteOffset = i;
        unit.byte = lead;

        if (lead < 0x80) {
            if (lead == '\t')
                unit.kind = DisplayUnit::Kind::Tab;
            else if (lead < 0x20 || lead == 0x7F)
                unit.kind = DisplayUnit::Kind::Control;
            else
                unit.codePoint = lead;
            units.push_back(unit);
            ++i;
            continue;
        }

        int length = 0;
        char32_t codePoint = 0;
        char32_t minimum = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            codePoint = lead & 0x1F;
            minimum = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            codePoint = lead & 0x0F;
            minimum = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            codePoint = lead & 0x07;
            minimum = 0x10000;
        }

        bool valid = length > 0 && i + length <= size;
        for (int k = 1; valid && k < length; ++k) {
            const unsigned char continuation = data[i + k];
            if ((continuation & 0xC0) != 0x80)
                valid = false;
            else
                codePoint = (codePoint << 6) | (continuation & 0x3F);
        }
        if (valid && (codePoint < minimum || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)))
            valid = false;

        if (!valid) {
            // Show the offending byte on its own and resynchronise at the next one.
            unit.kind = DisplayUnit::Kind::Invalid;
            units.push_back(unit);
            ++i;
            continue;
        }
        unit.codePoint = codePoint;
        unit.byteLength = quint8(length);
        units.push_back(unit);
        i += length;
    }
    return units;
}

std::vector<DisplayUnit> decodeLine(const QByteArray &line, Encoding encoding)
{
    if (encoding == Encoding::Utf8 || !isByteCompatible(encoding))
        return decodeUtf8Line(line);
    std::vector<DisplayUnit> units;
    units.reserve(size_t(line.size()));
    for (qint32 i = 0; i < qint32(line.size()); ++i) {
        const auto byte = static_cast<unsigned char>(line.at(i));
        DisplayUnit unit;
        unit.byteOffset = i;
        unit.byte = byte;
        if (byte == '\t') {
            unit.kind = DisplayUnit::Kind::Tab;
        } else if (byte < 0x20 || byte == 0x7F
                   || (byte >= 0x80 && byte < 0xA0 && (encoding == Encoding::Iso8859_1 || encoding == Encoding::Iso8859_15))) {
            unit.kind = DisplayUnit::Kind::Control; // C0, DEL, and the C1 controls of ISO-8859 (letters in the DOS code pages)
        } else if (const char32_t codePoint = singleByteCodePoint(encoding, byte)) {
            unit.codePoint = codePoint;
        } else {
            unit.kind = DisplayUnit::Kind::Invalid; // undefined in this code page
        }
        units.push_back(unit);
    }
    return units;
}

QString decodeToString(const QByteArray &line, Encoding encoding, std::vector<qint32> *byteOffsets)
{
    const std::vector<DisplayUnit> units = decodeLine(line, encoding);
    QString text;
    text.reserve(qsizetype(units.size()));
    if (byteOffsets) {
        byteOffsets->clear();
        byteOffsets->reserve(units.size() + 1);
    }
    for (const DisplayUnit &unit : units) {
        const char32_t codePoint = unit.kind == DisplayUnit::Kind::Text      ? unit.codePoint
                                   : unit.kind == DisplayUnit::Kind::Invalid ? char32_t(0xFFFD)
                                                                             : char32_t(unit.byte);
        const qsizetype before = text.size();
        if (QChar::requiresSurrogates(codePoint)) {
            text.append(QChar(QChar::highSurrogate(codePoint)));
            text.append(QChar(QChar::lowSurrogate(codePoint)));
        } else {
            text.append(QChar(char16_t(codePoint)));
        }
        if (byteOffsets) {
            for (qsizetype i = before; i < text.size(); ++i)
                byteOffsets->push_back(unit.byteOffset);
        }
    }
    if (byteOffsets)
        byteOffsets->push_back(qint32(line.size()));
    return text;
}

bool isWordByte(const QByteArray &bytes, qsizetype index)
{
    if (index < 0 || index >= bytes.size())
        return false;
    const auto c = static_cast<unsigned char>(bytes.at(index));
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

QString controlCharacterName(quint8 byte)
{
    static const char *const names[32] = {
        "NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS",  "HT",  "LF",
        "VT",  "FF",  "CR",  "SO",  "SI",  "DLE", "DC1", "DC2", "DC3", "DC4", "NAK",
        "SYN", "ETB", "CAN", "EM",  "SUB", "ESC", "FS",  "GS",  "RS",  "US"};
    if (byte < 32)
        return QString::fromLatin1(names[byte]);
    if (byte == 0x7F)
        return QStringLiteral("DEL");
    return invalidByteLabel(byte);
}

QString invalidByteLabel(quint8 byte)
{
    return QLatin1Char('x') + QString::number(byte, 16).toUpper().rightJustified(2, QLatin1Char('0'));
}

} // namespace wplus
