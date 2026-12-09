#include "ValueSearch.h"

#include "ByteOps.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>

namespace wplus::ValueSearch {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::ValueSearch", text);
}

constexpr qint64 kPiece = 1 << 20;

quint64 load(const char *data, int size, bool bigEndian)
{
    quint64 value = 0;
    for (int i = 0; i < size; ++i)
        value = (value << 8) | quint8(data[bigEndian ? i : size - 1 - i]);
    return value;
}

qint64 signExtend(quint64 value, int size)
{
    if (size >= 8)
        return qint64(value);
    const quint64 sign = quint64(1) << (size * 8 - 1);
    return qint64((value ^ sign) - sign);
}

double asFloat(quint64 bits, int size)
{
    if (size == 4)
        return double(std::bit_cast<float>(quint32(bits)));
    return std::bit_cast<double>(bits);
}

std::optional<double> parseFloat(const QString &text)
{
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    if (ok)
        return value;
    if (const std::optional<quint64> integer = ByteOps::parseOperand(text, 8))
        return double(qint64(*integer));
    return std::nullopt;
}

} // namespace

std::optional<Query> parse(const QString &input, Query query, QString *error)
{
    const auto fail = [error](const QString &message) -> std::optional<Query> {
        if (error)
            *error = message;
        return std::nullopt;
    };
    if (query.kind == Kind::Float && query.size != 4 && query.size != 8)
        query.size = 8;
    if (query.size != 1 && query.size != 2 && query.size != 4 && query.size != 8)
        query.size = 4;
    QString text = input.trimmed();
    if (text.isEmpty())
        return fail(tr("Type a value."));
    // Comparisons: the other end is the kind's limit.
    QString low;
    QString high;
    bool openLow = false;
    bool openHigh = false;
    bool exclusiveLow = false;
    bool exclusiveHigh = false;
    QString tolerance;
    if (text.startsWith(QLatin1String(">="))) {
        low = text.mid(2);
        openHigh = true;
    } else if (text.startsWith(QLatin1String("<="))) {
        high = text.mid(2);
        openLow = true;
    } else if (text.startsWith(QLatin1Char('>'))) {
        low = text.mid(1);
        openHigh = true;
        exclusiveLow = true;
    } else if (text.startsWith(QLatin1Char('<'))) {
        high = text.mid(1);
        openLow = true;
        exclusiveHigh = true;
    } else if (const qsizetype dots = text.indexOf(QLatin1String("..")); dots > 0) {
        low = text.left(dots);
        high = text.mid(dots + 2);
    } else {
        static const QRegularExpression plusMinus(QStringLiteral("\\s*(\\+-|±|\\+/-)\\s*"));
        const QRegularExpressionMatch match = plusMinus.match(text);
        if (match.hasMatch() && match.capturedStart() > 0) {
            tolerance = text.mid(match.capturedEnd());
            text = text.left(match.capturedStart());
        }
        low = high = text;
    }
    const QString bad = tr("\"%1\" is not a value of this type.");
    if (query.kind == Kind::Float) {
        std::optional<double> a = openLow ? std::optional<double>(-std::numeric_limits<double>::infinity()) : parseFloat(low);
        std::optional<double> b = openHigh ? std::optional<double>(std::numeric_limits<double>::infinity()) : parseFloat(high);
        if (!a)
            return fail(bad.arg(low.trimmed()));
        if (!b)
            return fail(bad.arg(high.trimmed()));
        if (*a == *b) {
            // One value: as close as the type can show it, or the tolerance typed.
            double delta = std::abs(*a) * (query.size == 4 ? 1e-6 : 1e-12);
            if (!tolerance.isEmpty()) {
                const std::optional<double> t = parseFloat(tolerance);
                if (!t || *t < 0)
                    return fail(bad.arg(tolerance));
                delta = *t;
            }
            *a -= delta;
            *b += delta;
        }
        if (exclusiveLow)
            *a = std::nextafter(*a, std::numeric_limits<double>::infinity());
        if (exclusiveHigh)
            *b = std::nextafter(*b, -std::numeric_limits<double>::infinity());
        if (*a > *b)
            return fail(tr("The range is empty."));
        query.minFloat = *a;
        query.maxFloat = *b;
        return query;
    }
    const int bits = query.size * 8;
    if (query.kind == Kind::Signed) {
        const qint64 lowest = bits >= 64 ? std::numeric_limits<qint64>::min() : -(qint64(1) << (bits - 1));
        const qint64 highest = bits >= 64 ? std::numeric_limits<qint64>::max() : (qint64(1) << (bits - 1)) - 1;
        const auto value = [&](const QString &t) -> std::optional<qint64> {
            const QString trimmed = t.trimmed();
            const std::optional<quint64> raw = ByteOps::parseOperand(trimmed, query.size);
            if (!raw)
                return std::nullopt;
            // Hex as typed is the bit pattern; a positive decimal number must fit as it is.
            const bool pattern = trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)
                                 || trimmed.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)
                                 || trimmed.endsWith(QLatin1Char('h'), Qt::CaseInsensitive);
            if (!pattern && !trimmed.startsWith(QLatin1Char('-')) && *raw > quint64(highest))
                return std::nullopt;
            return signExtend(*raw, query.size);
        };
        std::optional<qint64> a = openLow ? std::optional<qint64>(lowest) : value(low);
        std::optional<qint64> b = openHigh ? std::optional<qint64>(highest) : value(high);
        if (!a)
            return fail(bad.arg(low.trimmed()));
        if (!b)
            return fail(bad.arg(high.trimmed()));
        if (exclusiveLow) {
            if (*a == highest)
                return fail(tr("The range is empty."));
            ++*a;
        }
        if (exclusiveHigh) {
            if (*b == lowest)
                return fail(tr("The range is empty."));
            --*b;
        }
        if (*a > *b)
            return fail(tr("The range is empty."));
        query.minSigned = *a;
        query.maxSigned = *b;
        return query;
    }
    const quint64 highest = bits >= 64 ? ~quint64(0) : (quint64(1) << bits) - 1;
    const auto value = [&](const QString &t) -> std::optional<quint64> {
        if (t.trimmed().startsWith(QLatin1Char('-')))
            return std::nullopt;
        return ByteOps::parseOperand(t, query.size);
    };
    std::optional<quint64> a = openLow ? std::optional<quint64>(0) : value(low);
    std::optional<quint64> b = openHigh ? std::optional<quint64>(highest) : value(high);
    if (!a)
        return fail(bad.arg(low.trimmed()));
    if (!b)
        return fail(bad.arg(high.trimmed()));
    if (exclusiveLow) {
        if (*a == highest)
            return fail(tr("The range is empty."));
        ++*a;
    }
    if (exclusiveHigh) {
        if (*b == 0)
            return fail(tr("The range is empty."));
        --*b;
    }
    if (*a > *b)
        return fail(tr("The range is empty."));
    query.minUnsigned = *a;
    query.maxUnsigned = *b;
    return query;
}

QString format(QByteArrayView bytes, const Query &query)
{
    if (bytes.size() < query.size)
        return {};
    const quint64 raw = load(bytes.data(), query.size, query.bigEndian);
    switch (query.kind) {
    case Kind::Signed:
        return QString::number(signExtend(raw, query.size));
    case Kind::Unsigned:
        return QString::number(raw);
    case Kind::Float:
        return QString::number(asFloat(raw, query.size), 'g', query.size == 4 ? 9 : 17);
    }
    return {};
}

Result find(const Reader &read, qint64 from, qint64 to, const Query &query, const std::atomic_bool &cancelled, int maxHits,
            const std::function<void(int)> &progress)
{
    Result result;
    const int size = query.size;
    if (to - from < size)
        return result;
    // One integer: its bytes, found with a searcher; else every offset is decoded.
    const bool exact = (query.kind == Kind::Signed && query.minSigned == query.maxSigned)
                       || (query.kind == Kind::Unsigned && query.minUnsigned == query.maxUnsigned);
    QByteArray pattern;
    if (exact) {
        quint64 value = query.kind == Kind::Signed ? quint64(query.minSigned) : query.minUnsigned;
        pattern.resize(size);
        for (int i = 0; i < size; ++i) {
            pattern[query.bigEndian ? size - 1 - i : i] = char(value & 0xFF);
            value >>= 8;
        }
    }
    const auto matches = [&](const char *at) {
        const quint64 raw = load(at, size, query.bigEndian);
        switch (query.kind) {
        case Kind::Signed: {
            const qint64 v = signExtend(raw, size);
            return v >= query.minSigned && v <= query.maxSigned;
        }
        case Kind::Unsigned:
            return raw >= query.minUnsigned && raw <= query.maxUnsigned;
        case Kind::Float: {
            const double v = asFloat(raw, size);
            return !std::isnan(v) && v >= query.minFloat && v <= query.maxFloat;
        }
        }
        return false;
    };
    const qint64 total = std::max<qint64>(1, to - from);
    int lastPercent = -1;
    // Pieces overlap by size - 1 bytes, so a value across their border is found once.
    for (qint64 pos = from; pos <= to - size;) {
        if (cancelled) {
            result.cancelled = true;
            return result;
        }
        const qint64 length = std::min(kPiece + size - 1, to - pos);
        const QByteArray piece = read(pos, length);
        if (piece.size() < size)
            break;
        const qint64 last = qint64(piece.size()) - size; // the last start inside this piece
        const qint64 limit = std::min<qint64>(last, kPiece - 1);
        const auto add = [&](qint64 index) {
            if (int(result.hits.size()) >= maxHits) {
                result.truncated = true;
                return false;
            }
            result.hits.push_back({pos + index, format(QByteArrayView(piece).sliced(index, size), query)});
            return true;
        };
        if (exact && !query.aligned) {
            const std::boyer_moore_horspool_searcher searcher(pattern.begin(), pattern.end());
            auto it = piece.begin();
            while (true) {
                it = std::search(it, piece.end(), searcher);
                if (it == piece.end())
                    break;
                const qint64 index = it - piece.begin();
                if (index > limit)
                    break;
                if (!add(index))
                    return result;
                ++it;
            }
        } else {
            qint64 start = 0;
            if (query.aligned && (pos % size) != 0)
                start = size - pos % size;
            const qint64 step = query.aligned ? size : 1;
            const char *data = piece.constData();
            for (qint64 index = start; index <= limit; index += step) {
                if (exact ? std::memcmp(data + index, pattern.constData(), size_t(size)) == 0 : matches(data + index)) {
                    if (!add(index))
                        return result;
                }
            }
        }
        pos += limit + 1;
        if (progress) {
            const int percent = int((pos - from) * 100 / total);
            if (percent != lastPercent) {
                lastPercent = percent;
                progress(percent);
            }
        }
    }
    return result;
}

} // namespace wplus::ValueSearch
