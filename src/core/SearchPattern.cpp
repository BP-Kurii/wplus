#include "SearchPattern.h"

#include "LineDecoder.h"

#include <QByteArrayMatcher>
#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>

#include <vector>

namespace wplus {

namespace {

int hexValue(QChar c)
{
    if (c >= u'0' && c <= u'9')
        return c.unicode() - u'0';
    if (c >= u'a' && c <= u'f')
        return c.unicode() - u'a' + 10;
    if (c >= u'A' && c <= u'F')
        return c.unicode() - u'A' + 10;
    return -1;
}

QByteArray asciiLower(QByteArray bytes)
{
    for (char &c : bytes) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return bytes;
}

bool isAscii(const QString &text)
{
    for (QChar c : text) {
        if (c.unicode() >= 0x80)
            return false;
    }
    return true;
}

// Word characters for regular expressions, matching isWordByte() for ASCII.
const QString kWordClass = QStringLiteral("[\\p{L}\\p{N}_]");

} // namespace

std::optional<QByteArray> unescapeExtended(const QString &text, QString *error, Encoding encoding)
{
    QByteArray bytes;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c != u'\\') {
            const qsizetype length = c.isHighSurrogate() && i + 1 < text.size() ? 2 : 1;
            bytes.append(encodeText(text.mid(i, length), encoding));
            i += length - 1;
            continue;
        }
        if (++i >= text.size()) {
            if (error)
                *error = QCoreApplication::translate("wplus::SearchPattern", "The pattern ends with a single backslash.");
            return std::nullopt;
        }
        switch (text.at(i).unicode()) {
        case u'n': bytes.append('\n'); break;
        case u'r': bytes.append('\r'); break;
        case u't': bytes.append('\t'); break;
        case u'0': bytes.append('\0'); break;
        case u's': bytes.append(' '); break;
        case u'\\': bytes.append('\\'); break;
        case u'x': {
            const int high = i + 2 < text.size() ? hexValue(text.at(i + 1)) : -1;
            const int low = high >= 0 ? hexValue(text.at(i + 2)) : -1;
            if (low < 0) {
                if (error)
                    *error = QCoreApplication::translate("wplus::SearchPattern", "\\x needs two hexadecimal digits, e.g. \\x0A.");
                return std::nullopt;
            }
            bytes.append(char(high * 16 + low));
            i += 2;
            break;
        }
        case u'u': {
            uint codePoint = 0;
            for (int k = 1; k <= 4; ++k) {
                const int digit = i + k < text.size() ? hexValue(text.at(i + k)) : -1;
                if (digit < 0) {
                    if (error)
                        *error = QCoreApplication::translate("wplus::SearchPattern", "\\u needs four hexadecimal digits, e.g. \\u00E4.");
                    return std::nullopt;
                }
                codePoint = codePoint * 16 + uint(digit);
            }
            bytes.append(encodeText(QString(QChar(char16_t(codePoint))), encoding));
            i += 4;
            break;
        }
        default:
            if (error)
                *error = QCoreApplication::translate("wplus::SearchPattern", "Unknown escape sequence \\%1.").arg(text.at(i));
            return std::nullopt;
        }
    }
    return bytes;
}

std::optional<SearchPattern> SearchPattern::compile(const SearchQuery &query, QString *error, Encoding encoding)
{
    if (query.pattern.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("wplus::SearchPattern", "The search text is empty.");
        return std::nullopt;
    }

    SearchPattern pattern;
    pattern.m_query = query;
    pattern.m_encoding = internalEncoding(encoding);

    QString regex;
    switch (query.mode) {
    case SearchQuery::Mode::Regex:
        regex = query.pattern;
        break;
    case SearchQuery::Mode::Normal:
        if (query.matchCase || isAscii(query.pattern)) {
            int unrepresentable = 0;
            pattern.m_literal = encodeText(query.pattern, pattern.m_encoding, &unrepresentable);
            if (unrepresentable > 0) {
                if (error)
                    *error = QCoreApplication::translate("wplus::SearchPattern",
                                                         "The search text contains characters that %1 cannot represent.")
                                 .arg(encodingName({pattern.m_encoding, false}));
                return std::nullopt;
            }
        } else {
            regex = QRegularExpression::escape(query.pattern); // Unicode case folding
        }
        break;
    case SearchQuery::Mode::Extended: {
        const auto bytes = unescapeExtended(query.pattern, error, pattern.m_encoding);
        if (!bytes)
            return std::nullopt;
        pattern.m_literal = *bytes;
        break;
    }
    case SearchQuery::Mode::Structure:
        if (error)
            *error = QCoreApplication::translate("wplus::SearchPattern", "A structure path is not a text pattern.");
        return std::nullopt;
    case SearchQuery::Mode::Hex: {
        const auto parsed = parseHexPattern(query.pattern, error);
        if (!parsed)
            return std::nullopt;
        pattern.m_literal = parsed->bytes;
        if (parsed->masks.count(char(0xFF)) != parsed->masks.size())
            pattern.m_masks = parsed->masks;
        pattern.m_query.matchCase = true; // bytes are bytes
        pattern.m_query.wholeWord = false;
        break;
    }
    }

    if (!regex.isEmpty()) {
        if (query.wholeWord)
            regex = QStringLiteral("(?<!%1)(?:%2)(?!%1)").arg(kWordClass, regex);
        QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
        if (!query.matchCase)
            options |= QRegularExpression::CaseInsensitiveOption;
        pattern.m_regex = QRegularExpression(regex, options);
        if (!pattern.m_regex.isValid()) {
            if (error)
                *error = QCoreApplication::translate("wplus::SearchPattern", "Invalid regular expression: %1").arg(pattern.m_regex.errorString());
            return std::nullopt;
        }
        pattern.m_regex.optimize();
        pattern.m_useRegex = true;
        return pattern;
    }

    if (!pattern.m_query.matchCase)
        pattern.m_literal = asciiLower(pattern.m_literal);
    // A wildcard byte can be a line break too: such patterns are searched across lines.
    pattern.m_spansLines = pattern.m_literal.contains('\n') || pattern.m_literal.contains('\r') || !pattern.m_masks.isEmpty();
    pattern.prepareSearcher();
    return pattern;
}

std::optional<HexPattern> parseHexPattern(const QString &text, QString *error)
{
    QString cleaned = text;
    cleaned.remove(QRegularExpression(QStringLiteral("0[xX](?=[0-9A-Fa-f?])")));
    const auto fail = [&]() -> std::optional<HexPattern> {
        if (error)
            *error = QCoreApplication::translate(
                "wplus::SearchPattern", "Enter bytes in hex, e.g. \"48 8B ?? ?? E8\" (? or ?? stands for any byte, 4? for any second digit).");
        return std::nullopt;
    };
    const auto digit = [](QChar c) -> int {
        const char l = char(c.toLower().toLatin1());
        return l >= '0' && l <= '9' ? l - '0' : l >= 'a' && l <= 'f' ? l - 'a' + 10 : l == '?' ? 16 : -1;
    };
    HexPattern pattern;
    // Words split by spaces or commas; a lone "?" is a whole byte, the rest pairs of digits.
    for (const QString &word : cleaned.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts)) {
        if (word == QLatin1String("?")) {
            pattern.bytes += '\0';
            pattern.masks += '\0';
            continue;
        }
        if (word.size() % 2 != 0)
            return fail();
        for (qsizetype i = 0; i < word.size(); i += 2) {
            const int high = digit(word[i]);
            const int low = digit(word[i + 1]);
            if (high < 0 || low < 0)
                return fail();
            const int mask = (high == 16 ? 0 : 0xF0) | (low == 16 ? 0 : 0x0F);
            pattern.bytes += char(((high & 0xF) << 4 | (low & 0xF)) & mask);
            pattern.masks += char(mask);
        }
    }
    if (pattern.bytes.isEmpty() || std::all_of(pattern.masks.begin(), pattern.masks.end(), [](char m) { return m == 0; }))
        return fail(); // "??" alone would match everywhere
    return pattern;
}

void SearchPattern::prepareSearcher()
{
    for (int b = 0; b < 256; ++b)
        m_fold[size_t(b)] = quint8(!m_query.matchCase && b >= 'A' && b <= 'Z' ? b + ('a' - 'A') : b);
    const qsizetype n = m_literal.size();
    // A wildcard (also a half one, "4?") can stand for many bytes: no shift may jump over it.
    const auto partial = [this](qsizetype k) { return !m_masks.isEmpty() && quint8(m_masks[k]) != 0xFF; };
    qsizetype shift = n;
    for (qsizetype k = 0; k + 1 < n; ++k) {
        if (partial(k))
            shift = n - 1 - k;
    }
    m_skip.fill(shift);
    for (qsizetype k = 0; k + 1 < n; ++k) {
        if (!partial(k))
            m_skip[quint8(m_literal[k])] = std::min(m_skip[quint8(m_literal[k])], n - 1 - k);
    }
}

qsizetype SearchPattern::find(QByteArrayView haystack, qsizetype from) const
{
    const qsizetype n = m_literal.size();
    const qsizetype size = haystack.size();
    if (n == 0 || from < 0)
        return -1;
    const auto *text = reinterpret_cast<const quint8 *>(haystack.data());
    const auto *needle = reinterpret_cast<const quint8 *>(m_literal.constData());
    const quint8 last = needle[n - 1];
    // Hex patterns with wildcards compare the known bits only (bytes have no case: m_fold is
    // the identity there).
    const auto *masks = m_masks.isEmpty() ? nullptr : reinterpret_cast<const quint8 *>(m_masks.constData());
    const quint8 lastMask = masks ? masks[n - 1] : 0xFF;
    for (qsizetype i = from; i + n <= size;) {
        const quint8 tail = m_fold[text[i + n - 1]];
        if ((tail & lastMask) == last) {
            qsizetype j = n - 2;
            while (j >= 0 && (masks ? (text[i + j] & masks[j]) == needle[j] : m_fold[text[i + j]] == needle[j]))
                --j;
            if (j < 0)
                return i;
        }
        i += m_skip[tail];
    }
    return -1;
}

qsizetype SearchPattern::indexIn(QByteArrayView bytes, qsizetype from) const
{
    const auto isWord = [&bytes](qsizetype index) {
        if (index < 0 || index >= bytes.size())
            return false;
        const auto c = quint8(bytes[index]);
        return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    for (qsizetype index = find(bytes, from); index >= 0; index = find(bytes, index + 1)) {
        if (!m_query.wholeWord || (!isWord(index - 1) && !isWord(index + m_literal.size())))
            return index;
    }
    return -1;
}

bool SearchPattern::matchLine(QByteArrayView line, const std::function<bool(const LineMatch &)> &onMatch) const
{
    if (!m_useRegex) {
        for (qsizetype index = indexIn(line, 0); index >= 0; index = indexIn(line, index + m_literal.size())) {
            if (!onMatch({index, m_literal.size(), {}}))
                return false;
        }
        return true;
    }

    std::vector<qint32> offsets;
    const QString text = decodeToString(QByteArray::fromRawData(line.data(), line.size()), m_encoding, &offsets);
    QRegularExpressionMatchIterator it = m_regex.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        if (match.capturedLength(0) == 0)
            continue;
        const qsizetype start = offsets[size_t(match.capturedStart(0))];
        const qsizetype end = offsets[size_t(match.capturedEnd(0))];
        LineMatch lineMatch{start, end - start, {}};
        if (m_query.mode == SearchQuery::Mode::Regex)
            lineMatch.captures = match.capturedTexts();
        if (!onMatch(lineMatch))
            return false;
    }
    return true;
}

QByteArray SearchPattern::replacement(const QString &replaceWith, const QStringList &captures) const
{
    switch (m_query.mode) {
    case SearchQuery::Mode::Normal:
    case SearchQuery::Mode::Structure:
        return encodeText(replaceWith, m_encoding);
    case SearchQuery::Mode::Extended:
        return unescapeExtended(replaceWith, nullptr, m_encoding).value_or(encodeText(replaceWith, m_encoding));
    case SearchQuery::Mode::Hex: {
        // Hex bytes (a "??" in the replacement writes 00).
        const auto parsed = parseHexPattern(replaceWith);
        if (!parsed)
            return replaceWith.trimmed().isEmpty() ? QByteArray() : encodeText(replaceWith, m_encoding);
        return parsed->bytes;
    }
    case SearchQuery::Mode::Regex:
        break;
    }

    // $0..$99, ${n}, ${name}, \0..\9 and the escapes \n \r \t \\.
    const auto capture = [&](qsizetype index) { return index < captures.size() ? captures.at(index) : QString(); };
    QString result;
    for (qsizetype i = 0; i < replaceWith.size(); ++i) {
        const QChar c = replaceWith.at(i);
        const QChar next = i + 1 < replaceWith.size() ? replaceWith.at(i + 1) : QChar();
        if (c == u'$' && next.isDigit()) {
            qsizetype index = next.digitValue();
            ++i;
            if (i + 1 < replaceWith.size() && replaceWith.at(i + 1).isDigit()
                && index * 10 + replaceWith.at(i + 1).digitValue() < captures.size()) {
                index = index * 10 + replaceWith.at(++i).digitValue();
            }
            result += capture(index);
        } else if (c == u'$' && next == u'{') {
            const qsizetype close = replaceWith.indexOf(u'}', i + 2);
            if (close < 0) {
                result += c;
                continue;
            }
            const QString name = replaceWith.mid(i + 2, close - i - 2);
            bool numeric = false;
            const int index = name.toInt(&numeric);
            if (numeric) {
                result += capture(index);
            } else {
                const int named = int(m_regex.namedCaptureGroups().indexOf(name));
                result += named >= 0 ? capture(named) : QString();
            }
            i = close;
        } else if (c == u'\\' && next.isDigit()) {
            result += capture(next.digitValue());
            ++i;
        } else if (c == u'\\' && (next == u'n' || next == u'r' || next == u't' || next == u'\\')) {
            result += next == u'n' ? QChar(u'\n') : next == u'r' ? QChar(u'\r') : next == u't' ? QChar(u'\t') : QChar(u'\\');
            ++i;
        } else {
            result += c;
        }
    }
    return encodeText(result, m_encoding);
}

} // namespace wplus
