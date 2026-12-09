#include "ByteInspector.h"

#include "PieceTable.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>

#include <cmath>
#include <cstring>

namespace wplus {

namespace {

// `size` bytes from the start as an unsigned number in the byte order.
quint64 readUnsigned(QByteArrayView bytes, int size, ByteOrder order)
{
    quint64 value = 0;
    for (int i = 0; i < size; ++i) {
        const quint8 byte = quint8(bytes[order == ByteOrder::Little ? size - 1 - i : i]);
        value = (value << 8) | byte;
    }
    return value;
}

QByteArray ordered(quint64 value, int size, ByteOrder order)
{
    QByteArray bytes(size, char(0));
    for (int i = 0; i < size; ++i)
        bytes[order == ByteOrder::Little ? i : size - 1 - i] = char((value >> (8 * i)) & 0xFF);
    return bytes;
}

QString utc(const QDateTime &time)
{
    return time.isValid() ? time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) + QStringLiteral(" UTC") : QString();
}

std::optional<QString> nonEmpty(const QString &text)
{
    return text.isEmpty() ? std::nullopt : std::optional<QString>(text);
}

// "ä (U+00E4)"; control characters as "—".
QString character(char32_t code, const QString &text)
{
    return (code < 0x20 || code == 0x7F ? QStringLiteral("—") : text)
           + QStringLiteral(" (U+%1)").arg(QString::number(quint32(code), 16).toUpper().rightJustified(4, QLatin1Char('0')));
}

QString floatText(double value)
{
    if (std::isnan(value))
        return QStringLiteral("NaN");
    if (std::isinf(value))
        return value > 0 ? QStringLiteral("+Inf") : QStringLiteral("-Inf");
    return QString::number(value, 'g', 17);
}

} // namespace

std::vector<InspectedValue> inspectBytes(QByteArrayView bytes, ByteOrder order)
{
    std::vector<InspectedValue> values;
    const auto has = [&](int size) { return bytes.size() >= size; };
    const auto add = [&](InspectorType type, int size, std::optional<QString> value) {
        values.push_back({type, size, has(size) ? std::move(value) : std::nullopt});
    };
    const auto number = [&](int size, bool isSigned) -> std::optional<QString> {
        if (!has(size))
            return std::nullopt;
        const quint64 raw = readUnsigned(bytes, size, order);
        if (!isSigned)
            return QString::number(raw);
        const int shift = 64 - 8 * size;
        return QString::number(qint64(raw << shift) >> shift);
    };
    add(InspectorType::Int8, 1, number(1, true));
    add(InspectorType::UInt8, 1, number(1, false));
    add(InspectorType::Int16, 2, number(2, true));
    add(InspectorType::UInt16, 2, number(2, false));
    add(InspectorType::Int32, 4, number(4, true));
    add(InspectorType::UInt32, 4, number(4, false));
    add(InspectorType::Int64, 8, number(8, true));
    add(InspectorType::UInt64, 8, number(8, false));
    {
        std::optional<QString> text;
        if (has(4)) {
            const quint32 raw = quint32(readUnsigned(bytes, 4, order));
            float value;
            std::memcpy(&value, &raw, 4);
            text = floatText(value);
        }
        add(InspectorType::Float32, 4, text);
    }
    {
        std::optional<QString> text;
        if (has(8)) {
            const quint64 raw = readUnsigned(bytes, 8, order);
            double value;
            std::memcpy(&value, &raw, 8);
            text = floatText(value);
        }
        add(InspectorType::Float64, 8, text);
    }
    add(InspectorType::Binary, 1, has(1) ? std::optional<QString>(QString::number(quint8(bytes[0]), 2).rightJustified(8, QLatin1Char('0'))) : std::nullopt);
    {
        std::optional<QString> text;
        if (has(1)) {
            const quint8 byte = quint8(bytes[0]);
            text = byte >= 0x20 && byte < 0x7F ? QString(QChar(byte)) : QStringLiteral("—");
        }
        add(InspectorType::Ascii, 1, text);
    }
    {
        // The UTF-8 sequence starting here.
        std::optional<QString> text;
        int size = 1;
        if (has(1)) {
            const quint8 lead = quint8(bytes[0]);
            size = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
            if (size > 0 && has(size)) {
                const QString decoded = QString::fromUtf8(bytes.first(size));
                if (!decoded.contains(QChar::ReplacementCharacter) && decoded.size() >= 1)
                    text = character(decoded.toUcs4().value(0), decoded);
            }
            if (size == 0)
                size = 1;
        }
        values.push_back({InspectorType::Utf8, size, text});
    }
    {
        std::optional<QString> text;
        int size = 2;
        if (has(2)) {
            const char16_t first = char16_t(readUnsigned(bytes, 2, order));
            QString decoded = QString(QChar(first));
            if (QChar::isHighSurrogate(first) && has(4)) {
                decoded += QChar(char16_t(readUnsigned(bytes.sliced(2), 2, order)));
                size = 4;
            }
            const char32_t code = decoded.toUcs4().value(0);
            if (!decoded.toUcs4().isEmpty() && !QChar::isSurrogate(code))
                text = character(code, decoded);
        }
        values.push_back({InspectorType::Utf16, size, text});
    }
    {
        std::optional<QString> text;
        if (has(4))
            text = nonEmpty(utc(QDateTime::fromSecsSinceEpoch(qint64(quint32(readUnsigned(bytes, 4, order))), QTimeZone::UTC)));
        add(InspectorType::UnixTime32, 4, text);
    }
    {
        std::optional<QString> text;
        if (has(8)) {
            const qint64 seconds = qint64(readUnsigned(bytes, 8, order));
            if (seconds > -62135596800LL && seconds < 253402300800LL) // years 1-9999
                text = nonEmpty(utc(QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC)));
        }
        add(InspectorType::UnixTime64, 8, text);
    }
    {
        std::optional<QString> text;
        if (has(8)) {
            const quint64 ticks = readUnsigned(bytes, 8, order); // 100 ns since 1601-01-01
            const qint64 seconds = qint64(ticks / 10000000ULL) - 11644473600LL;
            if (ticks < 2650467743999999999ULL) // before the year 10000
                text = nonEmpty(utc(QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC)));
        }
        add(InspectorType::FileTime, 8, text);
    }
    {
        std::optional<QString> text;
        if (has(4)) {
            const quint16 time = quint16(readUnsigned(bytes, 2, order));
            const quint16 date = quint16(readUnsigned(bytes.sliced(2), 2, order));
            const QDate day(1980 + (date >> 9), (date >> 5) & 0xF, date & 0x1F);
            const QTime clock((time >> 11) & 0x1F, (time >> 5) & 0x3F, (time & 0x1F) * 2);
            if (day.isValid() && clock.isValid())
                text = day.toString(QStringLiteral("yyyy-MM-dd")) + QLatin1Char(' ') + clock.toString(QStringLiteral("HH:mm:ss"));
        }
        add(InspectorType::DosDateTime, 4, text);
    }
    {
        std::optional<QString> text;
        if (has(16)) {
            const QString a = QString::number(readUnsigned(bytes, 4, order), 16).rightJustified(8, QLatin1Char('0'));
            const QString b = QString::number(readUnsigned(bytes.sliced(4), 2, order), 16).rightJustified(4, QLatin1Char('0'));
            const QString c = QString::number(readUnsigned(bytes.sliced(6), 2, order), 16).rightJustified(4, QLatin1Char('0'));
            const QString d = hexString(bytes.sliced(8, 2), true, QChar());
            const QString e = hexString(bytes.sliced(10, 6), true, QChar());
            text = QStringLiteral("{%1-%2-%3-%4-%5}").arg(a.toUpper(), b.toUpper(), c.toUpper(), d, e);
        }
        add(InspectorType::Guid, 16, text);
    }
    return values;
}

int numberSize(InspectorType type)
{
    switch (type) {
    case InspectorType::Int8:
    case InspectorType::UInt8: return 1;
    case InspectorType::Int16:
    case InspectorType::UInt16: return 2;
    case InspectorType::Int32:
    case InspectorType::UInt32:
    case InspectorType::Float32: return 4;
    case InspectorType::Int64:
    case InspectorType::UInt64:
    case InspectorType::Float64: return 8;
    default: return 0;
    }
}

std::optional<QByteArray> encodeValue(InspectorType type, const QString &text, ByteOrder order)
{
    const int size = numberSize(type);
    if (size == 0)
        return std::nullopt;
    QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    bool ok = false;
    if (type == InspectorType::Float32 || type == InspectorType::Float64) {
        trimmed.replace(QLatin1Char(','), QLatin1Char('.'));
        const double value = trimmed.toDouble(&ok); // C locale: "." only
        if (!ok)
            return std::nullopt;
        if (type == InspectorType::Float32) {
            const float f = float(value);
            if (std::isinf(f) && !std::isinf(value))
                return std::nullopt; // too large for 32 bits
            quint32 raw;
            std::memcpy(&raw, &f, 4);
            return ordered(raw, 4, order);
        }
        quint64 raw;
        std::memcpy(&raw, &value, 8);
        return ordered(raw, 8, order);
    }
    const bool isSigned = type == InspectorType::Int8 || type == InspectorType::Int16 || type == InspectorType::Int32
                          || type == InspectorType::Int64;
    const bool hex = trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive);
    const QString digits = hex ? trimmed.mid(2) : trimmed;
    quint64 raw = 0;
    if (hex) {
        raw = digits.toULongLong(&ok, 16);
        if (!ok || (size < 8 && raw >> (8 * size)) != 0)
            return std::nullopt;
    } else if (isSigned) {
        const qint64 value = digits.toLongLong(&ok);
        if (!ok)
            return std::nullopt;
        if (size < 8) {
            const qint64 max = (qint64(1) << (8 * size - 1)) - 1;
            if (value > max || value < -max - 1)
                return std::nullopt;
        }
        raw = quint64(value);
    } else {
        if (digits.startsWith(QLatin1Char('-')))
            return std::nullopt;
        raw = digits.toULongLong(&ok);
        if (!ok || (size < 8 && raw >> (8 * size)) != 0)
            return std::nullopt;
    }
    return ordered(raw, size, order);
}

QString hexString(QByteArrayView bytes, bool upper, QChar separator)
{
    static const char upperDigits[] = "0123456789ABCDEF";
    static const char lowerDigits[] = "0123456789abcdef";
    const char *digits = upper ? upperDigits : lowerDigits;
    QString text;
    text.reserve(bytes.size() * 3);
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if (i > 0 && !separator.isNull())
            text += separator;
        const quint8 byte = quint8(bytes[i]);
        text += QLatin1Char(digits[byte >> 4]);
        text += QLatin1Char(digits[byte & 0xF]);
    }
    return text;
}

QString cArray(QByteArrayView bytes)
{
    QString text = QStringLiteral("{");
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if (i % 16 == 0)
            text += QStringLiteral("\n    ");
        text += QStringLiteral("0x") + hexString(bytes.sliced(i, 1));
        if (i + 1 < bytes.size())
            text += i % 16 == 15 ? QStringLiteral(",") : QStringLiteral(", ");
    }
    text += QStringLiteral("\n}");
    return text;
}

std::optional<QByteArray> bytesFromHex(const QString &text)
{
    QString digits = text;
    digits.remove(QRegularExpression(QStringLiteral("0[xX](?=[0-9A-Fa-f])")));
    digits.remove(QRegularExpression(QStringLiteral("[\\s,;:{}\\-]")));
    if (digits.isEmpty() || digits.size() % 2 != 0)
        return std::nullopt;
    QByteArray bytes;
    bytes.reserve(digits.size() / 2);
    for (qsizetype i = 0; i < digits.size(); i += 2) {
        bool ok = false;
        const uint value = digits.mid(i, 2).toUInt(&ok, 16);
        if (!ok)
            return std::nullopt;
        bytes += char(value);
    }
    return bytes;
}

namespace {

bool isUtf8(Encoding encoding)
{
    return encoding == Encoding::Utf8;
}

constexpr qint64 kCountBlock = 4 * 1024 * 1024;

} // namespace

qint64 countCharacters(QByteArrayView bytes, Encoding encoding)
{
    if (!isUtf8(encoding))
        return bytes.size();
    qint64 count = 0;
    for (const char c : bytes)
        count += (quint8(c) & 0xC0) != 0x80 ? 1 : 0;
    return count;
}

qint64 countCharacters(const PieceTable &text, Encoding encoding, const std::atomic_bool *cancelled, qint64 end)
{
    end = end < 0 ? text.size() : std::min(end, text.size());
    if (!isUtf8(encoding))
        return end;
    qint64 count = 0;
    for (qint64 at = 0; at < end; at += kCountBlock) {
        if (cancelled && *cancelled)
            return -1;
        count += countCharacters(text.read(at, std::min(kCountBlock, end - at)), encoding);
    }
    return count;
}

qint64 offsetOfCharacter(const PieceTable &text, Encoding encoding, qint64 index)
{
    if (index <= 0)
        return 0;
    if (!isUtf8(encoding))
        return std::min(index, text.size());
    qint64 seen = 0; // characters before the current block
    for (qint64 at = 0; at < text.size(); at += kCountBlock) {
        const QByteArray block = text.read(at, std::min(kCountBlock, text.size() - at));
        for (qsizetype i = 0; i < block.size(); ++i) {
            if ((quint8(block[i]) & 0xC0) != 0x80) {
                if (seen == index)
                    return at + i;
                ++seen;
            }
        }
    }
    return text.size();
}

bool looksBinary(QByteArrayView head)
{
    return head.first(std::min<qsizetype>(head.size(), 8192)).contains('\0');
}

std::optional<qint64> parseOffset(const QString &text, qint64 current)
{
    QString value = text.trimmed();
    int sign = 0;
    if (value.startsWith(QLatin1Char('+')) || value.startsWith(QLatin1Char('-'))) {
        sign = value.startsWith(QLatin1Char('+')) ? 1 : -1;
        value = value.mid(1).trimmed();
    }
    int base = 10;
    if (value.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
        base = 16;
        value = value.mid(2);
    } else if (value.startsWith(QLatin1Char('$')) || value.startsWith(QLatin1Char('#'))) {
        base = 16;
        value = value.mid(1);
    } else if (value.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        base = 16;
        value.chop(1);
    } else if (value.contains(QRegularExpression(QStringLiteral("[A-Fa-f]")))) {
        base = 16; // "1F" can only be hex
    }
    value.remove(QLatin1Char('_')).remove(QLatin1Char(' ')).remove(QLatin1Char('\''));
    bool ok = false;
    const qint64 number = value.toLongLong(&ok, base);
    if (!ok || number < 0)
        return std::nullopt;
    return sign == 0 ? number : current + sign * number;
}

} // namespace wplus
