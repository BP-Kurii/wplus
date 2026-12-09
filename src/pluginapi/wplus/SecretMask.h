#pragma once

// Passwords, keys and tokens found in text and replaced by placeholders: used
// by the AI assistant before text goes to a model and by w+'s command line before text goes to
// another program. Header-only, QtCore only (part of the plugin API's helpers, like Csv.h).

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <vector>

namespace wplus {

// Replaces passwords, keys and tokens by placeholders ("«SECRET_1»") before text goes to a model,
// and puts them back into what comes from it (the answer, the tools' input). One per chat: the
// same value always gets the same placeholder; the values are kept only in memory.
//
// What counts as a secret (a heuristic, never complete):
// - values of keys named like password, secret, token, api_key, client_secret, credentials ...
//   (key = value, key: value, "key": "value", <password>value</password>), not references
//   like ${VAR}, %env(X)%, {{var}}, $password, calls or member access;
// - well-known token formats (Anthropic, OpenAI, GitHub, GitLab, AWS, Slack, Google, JWT),
//   Bearer/Basic credentials, passwords in URLs (scheme://user:password@host), private keys;
// - the user's own patterns (regular expressions; group 1 if there is one, else the match);
// - known values (the API key in use).
class SecretMask
{
public:
    struct Range
    {
        qsizetype start = 0;
        qsizetype length = 0;
    };

    // Invalid patterns are left out (patternErrors() names them).
    void setPatterns(const QStringList &patterns);
    QStringList patternErrors() const { return m_errors; }
    // Exact values that are always secrets (8 characters at least).
    void addKnownValue(const QString &value);

    // `text` with every secret replaced by its placeholder.
    QString mask(const QString &text);
    // `text` with the placeholders of this chat replaced by their values; others stay.
    QString unmask(const QString &text) const;
    // Every string inside (objects, arrays) unmasked.
    QJsonValue unmask(const QJsonValue &value) const;

    // How many different secrets were replaced so far.
    int count() const { return int(m_values.size()); }
    // A new chat: forgets the values (the patterns and known values stay).
    void clear();

    // Where the secrets of `text` are (sorted, not overlapping); for tests.
    std::vector<Range> find(const QString &text) const;
    static QString placeholder(int number);

private:
    std::vector<QRegularExpression> m_patterns;
    QStringList m_errors;
    QStringList m_known;
    QHash<QString, int> m_numbers; // value -> its number
    QStringList m_values;          // number - 1 -> value
};

namespace secret_mask_detail {

// Names whose value is a secret (with any prefix: db_password, spring.datasource.password,
// X-Api-Key, MYSQL_ROOT_PASSWORD).
inline const QString kKeywords = QStringLiteral(
    "password|passwd|passphrase|pwd|secret|secret[_-]?key|token|access[_-]?token|refresh[_-]?token|auth[_-]?token|"
    "api[_-]?key|apikey|api[_-]?token|access[_-]?key|private[_-]?key|client[_-]?secret|credentials?|"
    "connection[_-]?string");

// key = value, key: value, "key": "value", key => 'value'; group 1 the key, 2..4 the value.
inline const QRegularExpression &keyValue()
{
    static const QRegularExpression re(
        QStringLiteral("(?<![A-Za-z0-9])[\"']?((?:[A-Za-z0-9]+[_.-])*(?:%1)|(?:[A-Za-z0-9]+[_.-])+pass)[\"']?"
                       "[ \\t]*(?:=>|:=|=|:)(?!=)[ \\t]*"
                       "(?:\"([^\"\\r\\n]*)\"|'([^'\\r\\n]*)'|([^\\s;,&\"'<>(){}\\[\\]]+))")
            .arg(kKeywords),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

// dbPassword = ..., clientSecret: ... (camelCase, so no separator before the keyword).
inline const QRegularExpression &camelKeyValue()
{
    static const QRegularExpression re(
        QStringLiteral("(?<![A-Za-z0-9])[\"']?([a-z][A-Za-z0-9]*(?:Password|Passwd|Passphrase|Pwd|Pass|Secret|SecretKey|Token|"
                       "AccessToken|RefreshToken|AuthToken|ApiKey|ApiToken|AccessKey|PrivateKey|ClientSecret|Credentials?|"
                       "ConnectionString))[\"']?"
                       "[ \\t]*(?:=>|:=|=|:)(?!=)[ \\t]*"
                       "(?:\"([^\"\\r\\n]*)\"|'([^'\\r\\n]*)'|([^\\s;,&\"'<>(){}\\[\\]]+))"));
    return re;
}

// <password>value</password>, <ns:apiKey>value</ns:apiKey>
inline const QRegularExpression &xmlElement()
{
    static const QRegularExpression re(
        QStringLiteral("<((?:[A-Za-z0-9_.-]*:)?[A-Za-z0-9_.-]*(?:password|passwd|passphrase|secret|token|api[_-]?key|"
                       "client[_-]?secret|private[_-]?key))>([^<\\r\\n]+)</\\1>"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

// Well-known token formats: the whole match.
inline const QRegularExpression &tokens()
{
    static const QRegularExpression re(QStringLiteral(
        "(?<![A-Za-z0-9_-])(?:sk-ant-[A-Za-z0-9_-]{20,}|sk-(?:proj-|svcacct-)?[A-Za-z0-9_-]{20,}|"
        "gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|glpat-[A-Za-z0-9_-]{20,}|AKIA[0-9A-Z]{16}|"
        "xox[abposr]-[A-Za-z0-9-]{10,}|AIza[0-9A-Za-z_-]{35}|"
        "eyJ[A-Za-z0-9_-]{8,}\\.eyJ[A-Za-z0-9_-]{8,}\\.[A-Za-z0-9_-]{8,})(?![A-Za-z0-9_-])"));
    return re;
}

// Authorization: Bearer xyz / Basic dXNlcjpwYXNz: group 1 (not a word of prose: it has a digit
// or a sign).
inline const QRegularExpression &authScheme()
{
    static const QRegularExpression re(
        QStringLiteral("(?<![A-Za-z0-9])(?:Bearer|Basic|bearer|basic)[ \\t]+"
                       "((?=[A-Za-z0-9._~+/=-]*[0-9._~+/=-])[A-Za-z0-9._~+/=-]{12,})"));
    return re;
}

// scheme://user:password@host: group 1.
inline const QRegularExpression &urlPassword()
{
    static const QRegularExpression re(QStringLiteral("[A-Za-z][A-Za-z0-9+.-]*://[^\\s:/@]+:([^\\s@/]+)@"));
    return re;
}

// -----BEGIN ... PRIVATE KEY----- body -----END ... PRIVATE KEY-----: group 1.
inline const QRegularExpression &privateKey()
{
    static const QRegularExpression re(
        QStringLiteral("-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----([\\s\\S]*?)-----END [A-Z0-9 ]*PRIVATE KEY-----"));
    return re;
}

inline const QRegularExpression &placeholders()
{
    static const QRegularExpression re(QStringLiteral("\u00abSECRET_(\\d+)\u00bb"));
    return re;
}

// A value that is no secret itself: empty, a reference, a type, a word for nothing.
inline bool isReference(const QString &value)
{
    const QString v = value.trimmed();
    if (v.size() < 3 || v.contains(QStringLiteral("\u00abSECRET_")))
        return true;
    const QChar first = v.front();
    if (first == QLatin1Char('$') || first == QLatin1Char('%') || first == QLatin1Char('{') || first == QLatin1Char('<')
        || first == QLatin1Char('@') || first == QLatin1Char('#') || first == QLatin1Char('*'))
        return true;
    if (v.count(first) == v.size())
        return true; // xxxx, ****
    static const QSet<QString> words{QStringLiteral("null"),     QStringLiteral("none"),    QStringLiteral("nil"),
                                     QStringLiteral("true"),     QStringLiteral("false"),   QStringLiteral("undefined"),
                                     QStringLiteral("string"),   QStringLiteral("str"),     QStringLiteral("int"),
                                     QStringLiteral("number"),   QStringLiteral("bool"),    QStringLiteral("boolean"),
                                     QStringLiteral("any"),      QStringLiteral("optional"), QStringLiteral("required"),
                                     QStringLiteral("bytes"),    QStringLiteral("char"),    QStringLiteral("text"),
                                     QStringLiteral("varchar"),  QStringLiteral("secretstr"), QStringLiteral("object"),
                                     QStringLiteral("redacted"), QStringLiteral("hidden"),  QStringLiteral("masked"),
                                     QStringLiteral("this"),     QStringLiteral("self"),    QStringLiteral("new"),
                                     QStringLiteral("await"),    QStringLiteral("function"), QStringLiteral("return")};
    return words.contains(v.toLower());
}

// An unquoted value that is code: a member (os.environ, $this->x, Config::KEY), followed by a
// call or an index.
inline bool isCode(const QString &text, qsizetype end, const QString &value)
{
    static const QRegularExpression member(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*(?:\\.|->|::)[A-Za-z_]"));
    if (member.match(value).hasMatch())
        return true;
    qsizetype i = end;
    while (i < text.size() && (text.at(i) == QLatin1Char(' ') || text.at(i) == QLatin1Char('\t')))
        ++i;
    return i < text.size() && (text.at(i) == QLatin1Char('(') || text.at(i) == QLatin1Char('['));
}

inline void addKeyValues(const QRegularExpression &re, const QString &text, std::vector<SecretMask::Range> &ranges)
{
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        for (int group = 2; group <= 4; ++group) {
            if (m.capturedStart(group) < 0)
                continue;
            const QString value = m.captured(group);
            if (isReference(value) || (group == 4 && isCode(text, m.capturedEnd(group), value)))
                break;
            ranges.push_back({m.capturedStart(group), m.capturedLength(group)});
            break;
        }
    }
}

inline void addGroup(const QRegularExpression &re, int group, const QString &text, std::vector<SecretMask::Range> &ranges,
              bool checkReference)
{
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const int g = m.capturedStart(group) >= 0 ? group : 0;
        if (m.capturedLength(g) == 0 || (checkReference && isReference(m.captured(g))))
            continue;
        ranges.push_back({m.capturedStart(g), m.capturedLength(g)});
    }
}

} // namespace secret_mask_detail

inline QString SecretMask::placeholder(int number)
{
    using namespace secret_mask_detail;
    return QStringLiteral("\u00abSECRET_%1\u00bb").arg(number);
}

inline void SecretMask::setPatterns(const QStringList &patterns)
{
    using namespace secret_mask_detail;
    m_patterns.clear();
    m_errors.clear();
    for (const QString &pattern : patterns) {
        if (pattern.trimmed().isEmpty())
            continue;
        QRegularExpression re(pattern);
        if (!re.isValid()) {
            m_errors << QStringLiteral("%1: %2").arg(pattern, re.errorString());
            continue;
        }
        m_patterns.push_back(re);
    }
}

inline void SecretMask::addKnownValue(const QString &value)
{
    using namespace secret_mask_detail;
    if (value.size() >= 8 && !m_known.contains(value))
        m_known << value;
}

inline void SecretMask::clear()
{
    using namespace secret_mask_detail;
    m_numbers.clear();
    m_values.clear();
}

inline std::vector<SecretMask::Range> SecretMask::find(const QString &text) const
{
    using namespace secret_mask_detail;
    std::vector<Range> ranges;
    if (text.isEmpty())
        return ranges;
    addGroup(privateKey(), 1, text, ranges, false);
    addGroup(tokens(), 0, text, ranges, false);
    addGroup(authScheme(), 1, text, ranges, false);
    addGroup(urlPassword(), 1, text, ranges, true);
    addGroup(xmlElement(), 2, text, ranges, true);
    addKeyValues(keyValue(), text, ranges);
    addKeyValues(camelKeyValue(), text, ranges);
    for (const QRegularExpression &re : m_patterns)
        addGroup(re, re.captureCount() >= 1 ? 1 : 0, text, ranges, false);
    for (const QString &known : m_known)
        for (qsizetype at = text.indexOf(known); at >= 0; at = text.indexOf(known, at + known.size()))
            ranges.push_back({at, known.size()});

    // A private key's body without the line breaks around it (the block keeps its shape).
    for (Range &range : ranges) {
        while (range.length > 0 && text.at(range.start).isSpace()) {
            ++range.start;
            --range.length;
        }
        while (range.length > 0 && text.at(range.start + range.length - 1).isSpace())
            --range.length;
    }
    ranges.erase(std::remove_if(ranges.begin(), ranges.end(), [](const Range &r) { return r.length <= 0; }), ranges.end());
    std::sort(ranges.begin(), ranges.end(), [](const Range &a, const Range &b) { return a.start < b.start; });
    std::vector<Range> merged;
    for (const Range &range : ranges) {
        if (!merged.empty() && range.start < merged.back().start + merged.back().length) {
            Range &last = merged.back();
            last.length = std::max(last.start + last.length, range.start + range.length) - last.start;
        } else {
            merged.push_back(range);
        }
    }
    return merged;
}

inline QString SecretMask::mask(const QString &text)
{
    using namespace secret_mask_detail;
    const std::vector<Range> ranges = find(text);
    if (ranges.empty())
        return text;
    QString result;
    result.reserve(text.size());
    qsizetype at = 0;
    for (const Range &range : ranges) {
        result += QStringView(text).mid(at, range.start - at);
        const QString value = text.mid(range.start, range.length);
        int number = m_numbers.value(value);
        if (number == 0) {
            m_values << value;
            number = int(m_values.size());
            m_numbers.insert(value, number);
        }
        result += placeholder(number);
        at = range.start + range.length;
    }
    result += QStringView(text).mid(at);
    return result;
}

inline QString SecretMask::unmask(const QString &text) const
{
    using namespace secret_mask_detail;
    if (m_values.isEmpty() || !text.contains(QStringLiteral("\u00abSECRET_")))
        return text;
    QString result;
    qsizetype at = 0;
    for (auto it = placeholders().globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const int number = m.captured(1).toInt();
        if (number < 1 || number > m_values.size())
            continue; // not one of this chat's: it stays
        result += QStringView(text).mid(at, m.capturedStart() - at);
        result += m_values.at(number - 1);
        at = m.capturedEnd();
    }
    result += QStringView(text).mid(at);
    return result;
}

inline QJsonValue SecretMask::unmask(const QJsonValue &value) const
{
    using namespace secret_mask_detail;
    if (m_values.isEmpty())
        return value;
    if (value.isString())
        return unmask(value.toString());
    if (value.isArray()) {
        QJsonArray array;
        for (const QJsonValue &item : value.toArray())
            array.append(unmask(item));
        return array;
    }
    if (value.isObject()) {
        QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            it.value() = unmask(it.value());
        return object;
    }
    return value;
}

} // namespace wplus
