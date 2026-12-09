#include "TextTools.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace wplus::TextTools {

namespace {

int hexValue(QChar c)
{
    const ushort u = c.unicode();
    if (u >= '0' && u <= '9')
        return u - '0';
    if (u >= 'a' && u <= 'f')
        return u - 'a' + 10;
    if (u >= 'A' && u <= 'F')
        return u - 'A' + 10;
    return -1;
}

int hexValue(char c)
{
    return hexValue(QChar::fromLatin1(c));
}

void appendCodePoint(QString &out, char32_t code)
{
    if (code > 0x10FFFF)
        code = 0xFFFD;
    if (QChar::requiresSurrogates(code)) {
        out += QChar(QChar::highSurrogate(code));
        out += QChar(QChar::lowSurrogate(code));
    } else {
        out += QChar(char16_t(code));
    }
}

} // namespace

// ---------------------------------------------------------------- encode and decode

QByteArray base64Encode(const QByteArray &bytes)
{
    return bytes.toBase64();
}

std::optional<QByteArray> base64Decode(const QByteArray &text)
{
    QByteArray clean;
    clean.reserve(text.size());
    bool url = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/'
                        || c == '=' || c == '-' || c == '_';
        if (!ok)
            return std::nullopt;
        url = url || c == '-' || c == '_';
        clean += c;
    }
    if (clean.isEmpty())
        return QByteArray();
    const auto options = (url ? QByteArray::Base64UrlEncoding : QByteArray::Base64Encoding) | QByteArray::AbortOnBase64DecodingErrors;
    const auto result = QByteArray::fromBase64Encoding(clean, options);
    if (!result)
        return std::nullopt;
    return result.decoded;
}

// ---------------------------------------------------------------- decoding tools

QByteArray xorBytes(const QByteArray &data, const QByteArray &key)
{
    if (key.isEmpty())
        return data;
    QByteArray out(data.size(), Qt::Uninitialized);
    const qsizetype length = key.size();
    for (qsizetype i = 0; i < data.size(); ++i)
        out[i] = char(data[i] ^ key[i % length]);
    return out;
}

QByteArray rotate(const QByteArray &text, int shift)
{
    shift = ((shift % 26) + 26) % 26;
    QByteArray out = text;
    for (char &c : out) {
        if (c >= 'a' && c <= 'z')
            c = char('a' + (c - 'a' + shift) % 26);
        else if (c >= 'A' && c <= 'Z')
            c = char('A' + (c - 'A' + shift) % 26);
    }
    return out;
}

QByteArray rot47(const QByteArray &text)
{
    QByteArray out = text;
    for (char &c : out) {
        if (c >= '!' && c <= '~')
            c = char('!' + (c - '!' + 47) % 94);
    }
    return out;
}

QByteArray standardBase64Alphabet()
{
    return QByteArrayLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=");
}

bool isBase64Alphabet(const QByteArray &alphabet)
{
    if (alphabet.size() != 64 && alphabet.size() != 65)
        return false;
    bool seen[256] = {};
    for (const char c : alphabet) {
        const auto u = quint8(c);
        if (seen[u] || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            return false;
        seen[u] = true;
    }
    return true;
}

QByteArray base64EncodeWith(const QByteArray &bytes, const QByteArray &alphabet)
{
    if (!isBase64Alphabet(alphabet))
        return {};
    const char pad = alphabet.size() == 65 ? alphabet[64] : '=';
    QByteArray out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (qsizetype i = 0; i < bytes.size(); i += 3) {
        const qsizetype left = std::min<qsizetype>(3, bytes.size() - i);
        quint32 group = quint32(quint8(bytes[i])) << 16;
        if (left > 1)
            group |= quint32(quint8(bytes[i + 1])) << 8;
        if (left > 2)
            group |= quint8(bytes[i + 2]);
        out += alphabet[(group >> 18) & 63];
        out += alphabet[(group >> 12) & 63];
        out += left > 1 ? alphabet[(group >> 6) & 63] : pad;
        out += left > 2 ? alphabet[group & 63] : pad;
    }
    return out;
}

std::optional<QByteArray> base64DecodeWith(const QByteArray &text, const QByteArray &alphabet)
{
    if (!isBase64Alphabet(alphabet))
        return std::nullopt;
    int values[256];
    std::fill(std::begin(values), std::end(values), -1);
    for (int i = 0; i < 64; ++i)
        values[quint8(alphabet[i])] = i;
    const char pad = alphabet.size() == 65 ? alphabet[64] : '=';
    QByteArray out;
    out.reserve(text.size() * 3 / 4);
    quint32 group = 0;
    int count = 0;
    bool padding = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (c == pad) {
            padding = true;
            continue;
        }
        const int value = values[quint8(c)];
        if (value < 0 || padding)
            return std::nullopt; // a foreign character, or data after the padding
        group = (group << 6) | quint32(value);
        if (++count == 4) {
            out += char(group >> 16);
            out += char(group >> 8);
            out += char(group);
            group = 0;
            count = 0;
        }
    }
    if (count == 1)
        return std::nullopt;
    if (count == 2)
        out += char(group >> 4);
    if (count == 3) {
        out += char(group >> 10);
        out += char(group >> 2);
    }
    return out;
}

double textScore(QByteArrayView bytes)
{
    const qsizetype n = std::min<qsizetype>(bytes.size(), 64 * 1024);
    if (n == 0)
        return 0;
    qsizetype printable = 0;
    qsizetype common = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const auto c = quint8(bytes[i]);
        if ((c >= 0x20 && c < 0x7F) || c == '\t' || c == '\n' || c == '\r')
            ++printable;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' ')
            ++common;
    }
    return 0.5 * double(printable) / double(n) + 0.5 * double(common) / double(n);
}

namespace {

std::vector<KeyGuess> guessKeys(const QByteArray &data, const QByteArray &known, int first, int last,
                                const std::function<QByteArray(const QByteArray &, int)> &decode)
{
    const QByteArray sample = data.left(64 * 1024);
    std::vector<KeyGuess> guesses;
    for (int key = first; key <= last; ++key) {
        const QByteArray out = decode(sample, key);
        if (!known.isEmpty() && !out.contains(known))
            continue;
        guesses.push_back({key, textScore(out)});
    }
    std::stable_sort(guesses.begin(), guesses.end(), [](const KeyGuess &a, const KeyGuess &b) { return a.score > b.score; });
    return guesses;
}

} // namespace

std::vector<KeyGuess> guessXorKeys(const QByteArray &data, const QByteArray &known)
{
    return guessKeys(data, known, 1, 255, [](const QByteArray &sample, int key) { return xorBytes(sample, QByteArray(1, char(key))); });
}

std::vector<KeyGuess> guessRotations(const QByteArray &data, const QByteArray &known)
{
    return guessKeys(data, known, 1, 25, [](const QByteArray &sample, int key) { return rotate(sample, key); });
}

QByteArray urlEncode(const QByteArray &bytes)
{
    return bytes.toPercentEncoding();
}

std::optional<QByteArray> urlDecode(const QByteArray &text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && (i + 2 >= text.size() || hexValue(text[i + 1]) < 0 || hexValue(text[i + 2]) < 0))
            return std::nullopt;
    }
    return QByteArray::fromPercentEncoding(text);
}

QString htmlEncode(const QString &text)
{
    QString out;
    out.reserve(text.size() + text.size() / 8);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&': out += QLatin1String("&amp;"); break;
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        case '"': out += QLatin1String("&quot;"); break;
        case '\'': out += QLatin1String("&#39;"); break;
        default: out += c;
        }
    }
    return out;
}

QString htmlDecode(const QString &text)
{
    static const QHash<QString, char32_t> named = {
        {QStringLiteral("amp"), '&'},     {QStringLiteral("lt"), '<'},       {QStringLiteral("gt"), '>'},
        {QStringLiteral("quot"), '"'},    {QStringLiteral("apos"), '\''},    {QStringLiteral("nbsp"), 0xA0},
        {QStringLiteral("copy"), 0xA9},   {QStringLiteral("reg"), 0xAE},     {QStringLiteral("trade"), 0x2122},
        {QStringLiteral("euro"), 0x20AC}, {QStringLiteral("pound"), 0xA3},   {QStringLiteral("yen"), 0xA5},
        {QStringLiteral("cent"), 0xA2},   {QStringLiteral("sect"), 0xA7},    {QStringLiteral("deg"), 0xB0},
        {QStringLiteral("plusmn"), 0xB1}, {QStringLiteral("times"), 0xD7},   {QStringLiteral("divide"), 0xF7},
        {QStringLiteral("micro"), 0xB5},  {QStringLiteral("para"), 0xB6},    {QStringLiteral("middot"), 0xB7},
        {QStringLiteral("laquo"), 0xAB},  {QStringLiteral("raquo"), 0xBB},   {QStringLiteral("bdquo"), 0x201E},
        {QStringLiteral("ldquo"), 0x201C}, {QStringLiteral("rdquo"), 0x201D}, {QStringLiteral("lsquo"), 0x2018},
        {QStringLiteral("rsquo"), 0x2019}, {QStringLiteral("sbquo"), 0x201A}, {QStringLiteral("ndash"), 0x2013},
        {QStringLiteral("mdash"), 0x2014}, {QStringLiteral("hellip"), 0x2026}, {QStringLiteral("bull"), 0x2022},
        {QStringLiteral("auml"), 0xE4},   {QStringLiteral("ouml"), 0xF6},    {QStringLiteral("uuml"), 0xFC},
        {QStringLiteral("Auml"), 0xC4},   {QStringLiteral("Ouml"), 0xD6},    {QStringLiteral("Uuml"), 0xDC},
        {QStringLiteral("szlig"), 0xDF},  {QStringLiteral("eacute"), 0xE9},  {QStringLiteral("egrave"), 0xE8},
        {QStringLiteral("agrave"), 0xE0}, {QStringLiteral("aacute"), 0xE1},  {QStringLiteral("ccedil"), 0xE7},
        {QStringLiteral("ntilde"), 0xF1}, {QStringLiteral("oslash"), 0xF8},  {QStringLiteral("aring"), 0xE5},
        {QStringLiteral("iexcl"), 0xA1},  {QStringLiteral("iquest"), 0xBF},  {QStringLiteral("shy"), 0xAD},
        {QStringLiteral("larr"), 0x2190}, {QStringLiteral("rarr"), 0x2192},  {QStringLiteral("uarr"), 0x2191},
        {QStringLiteral("darr"), 0x2193}, {QStringLiteral("hearts"), 0x2665}, {QStringLiteral("check"), 0x2713},
    };
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != QLatin1Char('&')) {
            out += text[i];
            continue;
        }
        const qsizetype semicolon = text.indexOf(QLatin1Char(';'), i + 1);
        if (semicolon < 0 || semicolon - i > 12) {
            out += text[i];
            continue;
        }
        const QStringView name = QStringView(text).sliced(i + 1, semicolon - i - 1);
        bool ok = false;
        char32_t code = 0;
        if (name.startsWith(QLatin1String("#x")) || name.startsWith(QLatin1String("#X")))
            code = name.sliced(2).toUInt(&ok, 16);
        else if (name.startsWith(QLatin1Char('#')))
            code = name.sliced(1).toUInt(&ok, 10);
        else if (const auto it = named.find(name.toString()); it != named.end()) {
            code = it.value();
            ok = true;
        }
        if (!ok) {
            out += text[i];
            continue;
        }
        appendCodePoint(out, code);
        i = semicolon;
    }
    return out;
}

QByteArray quotedPrintableEncode(const QByteArray &bytes)
{
    static const char hex[] = "0123456789ABCDEF";
    QByteArray out;
    int column = 0;
    const auto put = [&](const QByteArray &piece) {
        if (column + piece.size() > 75) { // soft line break: "=" at the end of a line of at most 76
            out += "=\r\n";
            column = 0;
        }
        out += piece;
        column += int(piece.size());
    };
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const auto c = static_cast<unsigned char>(bytes[i]);
        if (c == '\r' && i + 1 < bytes.size() && bytes[i + 1] == '\n') { // a real line break stays
            out += "\r\n";
            column = 0;
            ++i;
            continue;
        }
        if (c == '\n') {
            out += '\n';
            column = 0;
            continue;
        }
        const bool atLineEnd = i + 1 == bytes.size() || bytes[i + 1] == '\n' || bytes[i + 1] == '\r';
        const bool plain = (c >= 33 && c <= 126 && c != '=') || ((c == ' ' || c == '\t') && !atLineEnd);
        if (plain)
            put(QByteArray(1, char(c)));
        else
            {
            const char piece[] = {'=', hex[c >> 4], hex[c & 15]};
            put(QByteArray(piece, 3));
        }
    }
    return out;
}

std::optional<QByteArray> quotedPrintableDecode(const QByteArray &text)
{
    QByteArray out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '=') {
            out += c;
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '\n') { // soft line break
            ++i;
            continue;
        }
        if (i + 2 < text.size() && text[i + 1] == '\r' && text[i + 2] == '\n') {
            i += 2;
            continue;
        }
        if (i + 2 >= text.size() || hexValue(text[i + 1]) < 0 || hexValue(text[i + 2]) < 0)
            return std::nullopt;
        out += char(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
        i += 2;
    }
    return out;
}

QString jsonEscape(const QString &text)
{
    QString out;
    out.reserve(text.size() + 8);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '"': out += QLatin1String("\\\""); break;
        case '\\': out += QLatin1String("\\\\"); break;
        case '\n': out += QLatin1String("\\n"); break;
        case '\r': out += QLatin1String("\\r"); break;
        case '\t': out += QLatin1String("\\t"); break;
        case '\b': out += QLatin1String("\\b"); break;
        case '\f': out += QLatin1String("\\f"); break;
        default:
            if (c.unicode() < 0x20)
                out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
            else
                out += c;
        }
    }
    return out;
}

std::optional<QString> jsonUnescape(const QString &input)
{
    QStringView text(input);
    if (text.size() >= 2 && text.front() == QLatin1Char('"') && text.back() == QLatin1Char('"'))
        text = text.sliced(1, text.size() - 2);
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != QLatin1Char('\\')) {
            out += text[i];
            continue;
        }
        if (++i >= text.size())
            return std::nullopt;
        switch (text[i].unicode()) {
        case '"': out += QLatin1Char('"'); break;
        case '\\': out += QLatin1Char('\\'); break;
        case '/': out += QLatin1Char('/'); break;
        case 'n': out += QLatin1Char('\n'); break;
        case 'r': out += QLatin1Char('\r'); break;
        case 't': out += QLatin1Char('\t'); break;
        case 'b': out += QLatin1Char('\b'); break;
        case 'f': out += QLatin1Char('\f'); break;
        case 'u': {
            if (i + 4 >= text.size())
                return std::nullopt;
            uint code = 0;
            for (qsizetype k = 1; k <= 4; ++k) {
                const int v = hexValue(text[i + k]);
                if (v < 0)
                    return std::nullopt;
                code = code * 16 + uint(v);
            }
            out += QChar(char16_t(code)); // surrogate pairs come as two escapes
            i += 4;
            break;
        }
        default: return std::nullopt;
        }
    }
    return out;
}

QByteArray cEscape(const QByteArray &bytes)
{
    static const char hex[] = "0123456789abcdef";
    QByteArray out;
    out.reserve(bytes.size() + 8);
    for (const char ch : bytes) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '\a': out += "\\a"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\v': out += "\\v"; break;
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        default:
            if (c < 0x20 || c == 0x7F)
                {
                const char piece[] = {'\\', 'x', hex[c >> 4], hex[c & 15]};
                out.append(piece, 4);
            }
            else
                out += ch; // UTF-8 bytes stay
        }
    }
    return out;
}

std::optional<QByteArray> cUnescape(const QByteArray &text)
{
    QByteArray out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != '\\') {
            out += text[i];
            continue;
        }
        if (++i >= text.size())
            return std::nullopt;
        const char c = text[i];
        switch (c) {
        case 'a': out += '\a'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'v': out += '\v'; break;
        case 'e': out += '\x1B'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case '\'': out += '\''; break;
        case '?': out += '?'; break;
        case 'x': {
            int value = 0;
            int digits = 0;
            while (i + 1 < text.size() && digits < 2 && hexValue(text[i + 1]) >= 0) {
                value = value * 16 + hexValue(text[++i]);
                ++digits;
            }
            if (digits == 0)
                return std::nullopt;
            out += char(value);
            break;
        }
        case 'u':
        case 'U': {
            const int count = c == 'u' ? 4 : 8;
            if (i + count >= text.size())
                return std::nullopt;
            char32_t code = 0;
            for (int k = 1; k <= count; ++k) {
                const int v = hexValue(text[i + k]);
                if (v < 0)
                    return std::nullopt;
                code = code * 16 + char32_t(v);
            }
            QString one;
            appendCodePoint(one, code);
            out += one.toUtf8();
            i += count;
            break;
        }
        default:
            if (c >= '0' && c <= '7') { // octal, up to three digits
                int value = c - '0';
                for (int k = 0; k < 2 && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '7'; ++k)
                    value = value * 8 + (text[++i] - '0');
                out += char(value & 0xFF);
                break;
            }
            return std::nullopt;
        }
    }
    return out;
}

QString unicodeEscape(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) {
        if (c.unicode() < 0x80)
            out += c;
        else
            out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
    }
    return out;
}

QString unicodeUnescape(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != QLatin1Char('\\') || i + 1 >= text.size() || (text[i + 1] != QLatin1Char('u') && text[i + 1] != QLatin1Char('U'))) {
            out += text[i];
            continue;
        }
        const bool big = text[i + 1] == QLatin1Char('U');
        qsizetype start = i + 2;
        qsizetype end = start;
        if (!big && start < text.size() && text[start] == QLatin1Char('{')) { // \u{1F600}
            const qsizetype close = text.indexOf(QLatin1Char('}'), start);
            if (close > start + 1 && close - start <= 7) {
                bool ok = false;
                const uint code = QStringView(text).sliced(start + 1, close - start - 1).toUInt(&ok, 16);
                if (ok) {
                    appendCodePoint(out, code);
                    i = close;
                    continue;
                }
            }
            out += text[i];
            continue;
        }
        const int count = big ? 8 : 4;
        while (end < text.size() && end - start < count && hexValue(text[end]) >= 0)
            ++end;
        if (end - start != count) {
            out += text[i];
            continue;
        }
        const uint code = QStringView(text).sliced(start, count).toUInt(nullptr, 16);
        if (big)
            appendCodePoint(out, code);
        else
            out += QChar(char16_t(code)); // pairs of 😀 join by themselves
        i = end - 1;
    }
    return out;
}

// ---------------------------------------------------------------- JWT

std::optional<Jwt> decodeJwt(const QByteArray &token)
{
    const QList<QByteArray> parts = token.trimmed().split('.');
    if (parts.size() < 2 || parts.size() > 3 || parts[0].isEmpty() || parts[1].isEmpty())
        return std::nullopt;
    const auto decodePart = [](const QByteArray &part) -> std::optional<QByteArray> {
        const auto decoded = QByteArray::fromBase64Encoding(part, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded)
            return std::nullopt;
        return decoded.decoded;
    };
    const auto header = decodePart(parts[0]);
    const auto payload = decodePart(parts[1]);
    if (!header || !payload)
        return std::nullopt;
    QJsonParseError error;
    const QJsonDocument headerJson = QJsonDocument::fromJson(*header, &error);
    if (error.error != QJsonParseError::NoError || !headerJson.isObject())
        return std::nullopt;
    Jwt jwt;
    jwt.header = headerJson.toJson(QJsonDocument::Indented);
    jwt.algorithm = headerJson.object().value(QLatin1String("alg")).toString();
    jwt.signedToken = parts.size() == 3 && !parts[2].isEmpty();
    const QJsonDocument payloadJson = QJsonDocument::fromJson(*payload, &error);
    if (error.error == QJsonParseError::NoError && payloadJson.isObject()) {
        jwt.payload = payloadJson.toJson(QJsonDocument::Indented);
        const QJsonObject claims = payloadJson.object();
        for (const char *claim : {"iat", "nbf", "exp", "auth_time"}) {
            const QJsonValue value = claims.value(QLatin1String(claim));
            if (value.isDouble())
                jwt.times.push_back({QLatin1String(claim), QDateTime::fromSecsSinceEpoch(qint64(value.toDouble()), QTimeZone::UTC)});
        }
    } else {
        jwt.payload = *payload;
    }
    return jwt;
}

// ---------------------------------------------------------------- generate

QString uuid(bool upper, bool braces)
{
    QString id = QUuid::createUuid().toString(braces ? QUuid::WithBraces : QUuid::WithoutBraces);
    return upper ? id.toUpper() : id;
}

QString randomText(const RandomTextOptions &options)
{
    QString alphabet;
    if (options.lower)
        alphabet += QStringLiteral("abcdefghijklmnopqrstuvwxyz");
    if (options.upper)
        alphabet += QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    if (options.digits)
        alphabet += QStringLiteral("0123456789");
    if (options.symbols)
        alphabet += QStringLiteral("!#$%&()*+,-./:;<=>?@[]^_{|}~");
    if (options.avoidLookAlikes) {
        for (const QChar c : QStringLiteral("0Oo1lI|"))
            alphabet.remove(c);
    }
    if (alphabet.isEmpty() || options.length <= 0)
        return {};
    QRandomGenerator *random = QRandomGenerator::system(); // the operating system's secure source
    QString out;
    out.reserve(options.length);
    for (int i = 0; i < options.length; ++i)
        out += alphabet[qsizetype(random->bounded(quint32(alphabet.size())))];
    return out;
}

QString loremIpsum(int paragraphs, const QString &newline)
{
    static const QString first = QStringLiteral(
        "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore "
        "magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo "
        "consequat. Duis aute irure dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur. "
        "Excepteur sint occaecat cupidatat non proident, sunt in culpa qui officia deserunt mollit anim id est laborum.");
    static const QStringList words = QStringLiteral(
        "a ac accumsan aliquam aliquet ante arcu at auctor augue bibendum blandit commodo condimentum congue consequat "
        "convallis cras cursus dapibus diam dictum dignissim donec dui egestas eget eleifend elementum enim erat eros est "
        "et eu euismod facilisis faucibus felis fermentum feugiat fringilla fusce gravida habitant hendrerit iaculis id "
        "imperdiet in integer interdum justo lacinia lacus laoreet lectus leo libero ligula lobortis luctus maecenas "
        "massa mattis mauris metus mi molestie mollis morbi nam nec neque nibh nisi nisl non nulla nunc odio orci ornare "
        "pellentesque pharetra porta porttitor posuere praesent pretium proin pulvinar purus quam quis rhoncus risus "
        "rutrum sagittis sapien scelerisque sem semper sodales sollicitudin suscipit suspendisse tellus tempus tincidunt "
        "tortor tristique turpis ullamcorper ultrices ultricies urna varius vehicula vel velit venenatis vestibulum vitae "
        "vivamus viverra volutpat vulputate")
                                       .split(QLatin1Char(' '));
    QRandomGenerator random(20261118); // the same text every time
    QStringList out{first};
    for (int p = 1; p < paragraphs; ++p) {
        QString paragraph;
        const int sentences = 4 + int(random.bounded(4));
        for (int s = 0; s < sentences; ++s) {
            const int count = 6 + int(random.bounded(10));
            QString sentence;
            for (int w = 0; w < count; ++w) {
                QString word = words[qsizetype(random.bounded(quint32(words.size())))];
                if (w == 0)
                    word[0] = word[0].toUpper();
                sentence += (w == 0 ? QString() : (random.bounded(8) == 0 ? QStringLiteral(", ") : QStringLiteral(" "))) + word;
            }
            paragraph += (s == 0 ? QString() : QStringLiteral(" ")) + sentence + QLatin1Char('.');
        }
        out << paragraph;
    }
    return out.join(newline + newline);
}

QStringList dateTimeFormats()
{
    return {QStringLiteral("iso"),      QStringLiteral("isoUtc"),  QStringLiteral("date"), QStringLiteral("time"),
            QStringLiteral("dateTime"), QStringLiteral("rfc2822"), QStringLiteral("unix"), QStringLiteral("unixMs")};
}

QString formatDateTime(const QString &format, const QDateTime &moment, const QString &custom)
{
    const QDateTime local = moment.toLocalTime();
    if (format == QLatin1String("iso"))
        return local.toOffsetFromUtc(local.offsetFromUtc()).toString(Qt::ISODate);
    if (format == QLatin1String("isoUtc"))
        return moment.toUTC().toString(Qt::ISODate);
    if (format == QLatin1String("date"))
        return QLocale().toString(local.date(), QLocale::ShortFormat);
    if (format == QLatin1String("time"))
        return QLocale().toString(local.time(), QLocale::ShortFormat);
    if (format == QLatin1String("dateTime"))
        return QLocale().toString(local, QLocale::ShortFormat);
    if (format == QLatin1String("rfc2822"))
        return local.toString(Qt::RFC2822Date);
    if (format == QLatin1String("unix"))
        return QString::number(moment.toSecsSinceEpoch());
    if (format == QLatin1String("unixMs"))
        return QString::number(moment.toMSecsSinceEpoch());
    return local.toString(custom.isEmpty() ? QStringLiteral("yyyy-MM-dd HH:mm") : custom);
}

// ---------------------------------------------------------------- convert

std::optional<QString> convertUnixTime(const QString &input)
{
    const QString text = input.trimmed();
    bool ok = false;
    const qint64 number = text.toLongLong(&ok);
    if (ok && !text.isEmpty()) {
        const qsizetype digits = text.size() - (text.startsWith(QLatin1Char('-')) ? 1 : 0);
        QDateTime moment;
        if (digits <= 11)
            moment = QDateTime::fromSecsSinceEpoch(number, QTimeZone::UTC);
        else if (digits <= 14)
            moment = QDateTime::fromMSecsSinceEpoch(number, QTimeZone::UTC);
        else
            moment = QDateTime::fromMSecsSinceEpoch(number / 1000, QTimeZone::UTC);
        if (!moment.isValid())
            return std::nullopt;
        return moment.time().msec() != 0 ? moment.toString(Qt::ISODateWithMs) : moment.toString(Qt::ISODate);
    }
    for (const Qt::DateFormat format : {Qt::ISODateWithMs, Qt::ISODate, Qt::RFC2822Date}) {
        QDateTime moment = QDateTime::fromString(text, format);
        if (moment.isValid())
            return QString::number(moment.toSecsSinceEpoch());
    }
    QDateTime moment = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss")); // local time
    if (!moment.isValid())
        moment = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd"));
    if (moment.isValid())
        return QString::number(moment.toSecsSinceEpoch());
    return std::nullopt;
}

std::optional<QString> convertNumbers(const QString &text, NumberBase base)
{
    static const QRegularExpression number(
        QStringLiteral("(-?)(0[xX][0-9A-Fa-f]+|0[bB][01]+|0[oO][0-7]+|[0-9A-Fa-f]*[0-9][0-9A-Fa-f]*|[0-9A-Fa-f]+)(?![\\w.])"));
    QString out;
    qsizetype last = 0;
    bool any = false;
    auto it = number.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (m.capturedStart() > 0 && (text[m.capturedStart() - 1].isLetterOrNumber() || text[m.capturedStart() - 1] == QLatin1Char('_')))
            continue;
        QString digits = m.captured(2);
        int from = 10;
        if (digits.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            from = 16;
            digits = digits.mid(2);
        } else if (digits.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)) {
            from = 2;
            digits = digits.mid(2);
        } else if (digits.startsWith(QLatin1String("0o"), Qt::CaseInsensitive)) {
            from = 8;
            digits = digits.mid(2);
        } else if (digits.contains(QRegularExpression(QStringLiteral("[A-Fa-f]")))) {
            from = 16;
        }
        bool ok = false;
        const qulonglong value = digits.toULongLong(&ok, from);
        if (!ok)
            return std::nullopt; // too large
        const bool negative = !m.captured(1).isEmpty();
        QString converted;
        switch (base) {
        case NumberBase::Decimal: converted = (negative ? QStringLiteral("-") : QString()) + QString::number(value); break;
        case NumberBase::Hex: converted = QStringLiteral("0x") + QString::number(value, 16).toUpper(); break;
        case NumberBase::Binary: converted = QStringLiteral("0b") + QString::number(value, 2); break;
        case NumberBase::Octal: converted = QStringLiteral("0o") + QString::number(value, 8); break;
        }
        if (negative && base != NumberBase::Decimal)
            converted.prepend(QLatin1Char('-'));
        out += QStringView(text).sliced(last, m.capturedStart() - last);
        out += converted;
        last = m.capturedEnd();
        any = true;
    }
    if (!any)
        return std::nullopt;
    out += QStringView(text).sliced(last);
    return out;
}

QStringList splitWords(const QString &identifier)
{
    QStringList words;
    QString current;
    const auto flush = [&] {
        if (!current.isEmpty())
            words << current;
        current.clear();
    };
    for (qsizetype i = 0; i < identifier.size(); ++i) {
        const QChar c = identifier[i];
        if (!c.isLetterOrNumber()) { // _ - . space and the like separate words
            flush();
            continue;
        }
        if (!current.isEmpty()) {
            const QChar previous = current.back();
            const bool next = i + 1 < identifier.size() && identifier[i + 1].isLower();
            if ((previous.isLower() && c.isUpper()) || (previous.isUpper() && c.isUpper() && next))
                flush(); // fooBar -> foo Bar, HTTPServer -> HTTP Server
        }
        current += c;
    }
    flush();
    return words;
}

QString convertCase(const QString &text, CaseStyle style)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &line : lines) {
        const bool cr = line.endsWith(QLatin1Char('\r'));
        if (cr)
            line.chop(1);
        // Keep the blanks around the line's text (indentation).
        qsizetype start = 0;
        while (start < line.size() && line[start].isSpace())
            ++start;
        qsizetype end = line.size();
        while (end > start && line[end - 1].isSpace())
            --end;
        const QStringList words = splitWords(line.mid(start, end - start));
        QString joined;
        for (qsizetype w = 0; w < words.size(); ++w) {
            const QString word = words[w];
            switch (style) {
            case CaseStyle::Camel:
            case CaseStyle::Pascal: {
                QString part = word.toLower();
                if (w > 0 || style == CaseStyle::Pascal)
                    part[0] = part[0].toUpper();
                joined += part;
                break;
            }
            case CaseStyle::Snake: joined += (w ? QStringLiteral("_") : QString()) + word.toLower(); break;
            case CaseStyle::Kebab: joined += (w ? QStringLiteral("-") : QString()) + word.toLower(); break;
            case CaseStyle::Constant: joined += (w ? QStringLiteral("_") : QString()) + word.toUpper(); break;
            }
        }
        line = line.left(start) + joined + line.mid(end) + (cr ? QStringLiteral("\r") : QString());
    }
    return lines.join(QLatin1Char('\n'));
}

// ---------------------------------------------------------------- text statistics


} // namespace wplus::TextTools
