#include "ByteOps.h"

#include <QCoreApplication>

#include <algorithm>
#include <limits>

namespace wplus::ByteOps {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::ByteOps", text);
}

quint64 mask(int unit)
{
    return unit >= 8 ? ~quint64(0) : (quint64(1) << (unit * 8)) - 1;
}

qint64 signExtend(quint64 value, int unit)
{
    if (unit >= 8)
        return qint64(value);
    const int bits = unit * 8;
    const quint64 sign = quint64(1) << (bits - 1);
    return qint64((value ^ sign) - sign);
}

quint64 load(const char *data, int unit, bool bigEndian)
{
    quint64 value = 0;
    for (int i = 0; i < unit; ++i) {
        const quint64 byte = quint8(data[bigEndian ? i : unit - 1 - i]);
        value = (value << 8) | byte;
    }
    return value;
}

void store(char *data, quint64 value, int unit, bool bigEndian)
{
    for (int i = 0; i < unit; ++i) {
        data[bigEndian ? unit - 1 - i : i] = char(value & 0xFF);
        value >>= 8;
    }
}

} // namespace

bool needsOperand(Op op)
{
    switch (op) {
    case Op::Not:
    case Op::Negate:
    case Op::SwapOrder:
    case Op::Reverse:
    case Op::Fill:
        return false;
    default:
        return true;
    }
}

std::optional<QByteArray> apply(const QByteArray &bytes, const Options &options, QString *error)
{
    const int unit = std::clamp(options.unit, 1, 8);
    QByteArray out = bytes;
    if (options.op == Op::Reverse) {
        std::reverse(out.begin(), out.end());
        return out;
    }
    if (options.op == Op::Fill) {
        if (options.pattern.isEmpty()) {
            if (error)
                *error = tr("The fill pattern is empty.");
            return std::nullopt;
        }
        for (qsizetype i = 0; i < out.size(); ++i)
            out[i] = options.pattern[i % options.pattern.size()];
        return out;
    }
    const quint64 m = mask(unit);
    const quint64 operand = options.operand & m;
    if ((options.op == Op::Divide || options.op == Op::Modulo) && operand == 0) {
        if (error)
            *error = tr("Division by zero.");
        return std::nullopt;
    }
    const int bits = unit * 8;
    const qsizetype units = out.size() / unit;
    char *data = out.data();
    for (qsizetype k = 0; k < units; ++k) {
        char *at = data + k * unit;
        const quint64 x = load(at, unit, options.bigEndian);
        quint64 r = x;
        const int shift = int(operand % quint64(bits));
        switch (options.op) {
        case Op::Set: r = operand; break;
        case Op::Add: r = x + operand; break;
        case Op::Subtract: r = x - operand; break;
        case Op::Multiply: r = x * operand; break;
        case Op::Divide:
            if (options.isSigned) {
                const qint64 a = signExtend(x, unit);
                const qint64 b = signExtend(operand, unit);
                r = (b == -1 && a == std::numeric_limits<qint64>::min()) ? quint64(a) : quint64(a / b);
            } else {
                r = x / operand;
            }
            break;
        case Op::Modulo:
            if (options.isSigned) {
                const qint64 a = signExtend(x, unit);
                const qint64 b = signExtend(operand, unit);
                r = b == -1 ? 0 : quint64(a % b);
            } else {
                r = x % operand;
            }
            break;
        case Op::And: r = x & operand; break;
        case Op::Or: r = x | operand; break;
        case Op::Xor: r = x ^ operand; break;
        case Op::Not: r = ~x; break;
        case Op::Negate: r = quint64(0) - x; break;
        case Op::ShiftLeft: r = operand >= quint64(bits) ? 0 : x << operand; break;
        case Op::ShiftRight:
            if (options.isSigned)
                r = quint64(signExtend(x, unit) >> std::min<quint64>(operand, 63));
            else
                r = operand >= quint64(bits) ? 0 : x >> operand;
            break;
        case Op::RotateLeft: r = shift == 0 ? x : ((x << shift) | (x >> (bits - shift))); break;
        case Op::RotateRight: r = shift == 0 ? x : ((x >> shift) | (x << (bits - shift))); break;
        case Op::SwapOrder: store(at, x, unit, !options.bigEndian); continue;
        case Op::Reverse:
        case Op::Fill: break;
        }
        store(at, r & m, unit, options.bigEndian);
    }
    return out;
}

std::optional<quint64> parseOperand(const QString &input, int unit)
{
    QString text = input.trimmed();
    text.remove(QLatin1Char('_'));
    if (text.isEmpty())
        return std::nullopt;
    bool negative = false;
    if (text.startsWith(QLatin1Char('-'))) {
        negative = true;
        text = text.mid(1).trimmed();
    } else if (text.startsWith(QLatin1Char('+'))) {
        text = text.mid(1).trimmed();
    }
    int base = 10;
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        base = 16;
        text = text.mid(2);
    } else if (text.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)) {
        base = 2;
        text = text.mid(2);
    } else if (text.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        base = 16;
        text.chop(1);
    }
    bool ok = false;
    const quint64 value = text.toULongLong(&ok, base);
    if (!ok)
        return std::nullopt;
    const int u = std::clamp(unit, 1, 8);
    const quint64 m = mask(u);
    if (negative) {
        const quint64 limit = u >= 8 ? (quint64(1) << 63) : (quint64(1) << (u * 8 - 1));
        if (value > limit)
            return std::nullopt;
        return (quint64(0) - value) & m;
    }
    if (value > m)
        return std::nullopt;
    return value;
}

std::optional<QByteArray> parseHexPattern(const QString &input)
{
    QString text = input;
    text.remove(QLatin1Char(' ')).remove(QLatin1Char(',')).remove(QLatin1Char('\t'));
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        text = text.mid(2);
    if (text.isEmpty() || text.size() % 2 != 0)
        return std::nullopt;
    QByteArray bytes;
    for (qsizetype i = 0; i < text.size(); i += 2) {
        bool ok = false;
        const uint value = text.mid(i, 2).toUInt(&ok, 16);
        if (!ok)
            return std::nullopt;
        bytes += char(value);
    }
    return bytes;
}

} // namespace wplus::ByteOps
