#pragma once

// Reads YAML into a DataValue: shared by w+'s core (the API import
// of OpenAPI files) and the YAML plugin (Language > Convert To), header-only so the plugin
// needs no w+ library. Covers what configuration and API description files use: block
// mappings and sequences (also "- key: value"), plain, quoted and block scalars (| and > with
// - and +), flow collections ([a, b], {a: 1}), comments, anchors and aliases (& and *), the
// merge key (<<), core types (null, booleans, integers, floats). Only the first document is
// read. Tags (!!str ...) are ignored. Keys keep their order.

#include "DataValue.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>

#include <stdexcept>

namespace wplus {

namespace YamlValue {

namespace detail {


class YamlText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::YamlReader)
};

struct YamlError : std::runtime_error
{
    YamlError(const QString &message, int line)
        : std::runtime_error("yaml")
        , text(message)
        , line(line)
    {
    }
    QString text;
    int line;
};

inline int indentOf(const QString &line)
{
    int i = 0;
    while (i < line.size() && line[i] == QLatin1Char(' '))
        ++i;
    return i;
}

// The position of a comment (" #" outside quotes), or -1.
inline qsizetype commentAt(const QString &text)
{
    QChar quote;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            if (c == quote) {
                if (quote == QLatin1Char('\'') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\''))
                    ++i;
                else
                    quote = QChar();
            } else if (quote == QLatin1Char('"') && c == QLatin1Char('\\')) {
                ++i;
            }
            continue;
        }
        if ((c == QLatin1Char('"') || c == QLatin1Char('\'')) && (i == 0 || text[i - 1].isSpace() || QStringLiteral("[{,:").contains(text[i - 1])))
            quote = c;
        else if (c == QLatin1Char('#') && (i == 0 || text[i - 1].isSpace()))
            return i;
    }
    return -1;
}

inline QString withoutComment(const QString &text)
{
    const qsizetype at = commentAt(text);
    return (at >= 0 ? text.left(at) : text).trimmed();
}

inline bool isBlankLine(const QString &line)
{
    const QString t = line.trimmed();
    return t.isEmpty() || t.startsWith(QLatin1Char('#'));
}

// "key: value": the position of the separating colon, or -1.
inline qsizetype keyColon(const QString &text)
{
    if (text.isEmpty())
        return -1;
    qsizetype i = 0;
    if (text[0] == QLatin1Char('"') || text[0] == QLatin1Char('\'')) {
        const QChar quote = text[0];
        for (i = 1; i < text.size(); ++i) {
            if (text[i] == QLatin1Char('\\') && quote == QLatin1Char('"')) {
                ++i;
                continue;
            }
            if (text[i] == quote) {
                if (quote == QLatin1Char('\'') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\'')) {
                    ++i;
                    continue;
                }
                break;
            }
        }
        ++i;
        while (i < text.size() && text[i] == QLatin1Char(' '))
            ++i;
        return i < text.size() && text[i] == QLatin1Char(':') && (i + 1 >= text.size() || text[i + 1].isSpace()) ? i : -1;
    }
    if (QStringLiteral("[{&*!|>%@`").contains(text[0]) || (text[0] == QLatin1Char('-') && (text.size() == 1 || text[1].isSpace())))
        return -1;
    for (i = 0; i < text.size(); ++i) {
        if (text[i] == QLatin1Char('#') && i > 0 && text[i - 1].isSpace())
            return -1;
        if (text[i] == QLatin1Char(':') && (i + 1 >= text.size() || text[i + 1].isSpace()))
            return i;
    }
    return -1;
}

inline QString unquote(const QString &text, int line)
{
    if (text.size() < 2)
        throw YamlError(YamlText::tr("An unclosed quote."), line);
    const QString inner = text.mid(1, text.size() - 2);
    if (text[0] == QLatin1Char('\''))
        return QString(inner).replace(QStringLiteral("''"), QStringLiteral("'"));
    QString out;
    for (qsizetype i = 0; i < inner.size(); ++i) {
        const QChar c = inner[i];
        if (c != QLatin1Char('\\') || i + 1 >= inner.size()) {
            out += c;
            continue;
        }
        const QChar e = inner[++i];
        switch (e.unicode()) {
        case 'n': out += QLatin1Char('\n'); break;
        case 't': out += QLatin1Char('\t'); break;
        case 'r': out += QLatin1Char('\r'); break;
        case '0': out += QChar(0); break;
        case 'b': out += QChar(8); break;
        case 'e': out += QChar(27); break;
        case ' ': out += QLatin1Char(' '); break;
        case '/': out += QLatin1Char('/'); break;
        case '"': out += QLatin1Char('"'); break;
        case '\\': out += QLatin1Char('\\'); break;
        case 'x':
        case 'u':
        case 'U': {
            const int digits = e == QLatin1Char('x') ? 2 : e == QLatin1Char('u') ? 4 : 8;
            bool ok = false;
            const uint code = inner.mid(i + 1, digits).toUInt(&ok, 16);
            if (!ok)
                throw YamlError(YamlText::tr("A bad escape sequence."), line);
            out += QString::fromUcs4(reinterpret_cast<const char32_t *>(&code), 1);
            i += digits;
            break;
        }
        default:
            out += QLatin1Char('\\');
            out += e;
        }
    }
    return out;
}

inline DataValue plainScalar(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || t == QLatin1String("~") || t == QLatin1String("null") || t == QLatin1String("Null") || t == QLatin1String("NULL"))
        return DataValue::null();
    if (t == QLatin1String("true") || t == QLatin1String("True") || t == QLatin1String("TRUE"))
        return DataValue::boolean(true);
    if (t == QLatin1String("false") || t == QLatin1String("False") || t == QLatin1String("FALSE"))
        return DataValue::boolean(false);
    if (isJsonNumber(t))
        return DataValue::number(t); // as written
    static const QRegularExpression integer(QStringLiteral("^[-+]?[0-9]+$"));
    static const QRegularExpression floating(QStringLiteral("^[-+]?(\\.[0-9]+|[0-9]+(\\.[0-9]*)?)([eE][-+]?[0-9]+)?$"));
    if (integer.match(t).hasMatch()) { // "+5", "007"
        bool ok = false;
        const qlonglong value = t.toLongLong(&ok);
        if (ok)
            return DataValue::number(QString::number(value));
    }
    if (floating.match(t).hasMatch()) { // ".5", "1."
        bool ok = false;
        const double value = t.toDouble(&ok);
        if (ok)
            return DataValue::number(QString::number(value, 'g', 17));
    }
    if (t.startsWith(QLatin1String("0x"))) {
        bool ok = false;
        const qlonglong value = t.mid(2).toLongLong(&ok, 16);
        if (ok)
            return DataValue::number(QString::number(value));
    }
    if (t.startsWith(QLatin1String("0o"))) {
        bool ok = false;
        const qlonglong value = t.mid(2).toLongLong(&ok, 8);
        if (ok)
            return DataValue::number(QString::number(value));
    }
    return DataValue::string(t);
}

// Inserts or replaces `key` (a later duplicate replaces the value, keeping the first place).
inline void setMember(DataValue &object, const QString &key, DataValue value)
{
    for (auto &[name, existing] : object.members) {
        if (name == key) {
            existing = std::move(value);
            return;
        }
    }
    object.members.emplace_back(key, std::move(value));
}

class Parser
{
public:
    explicit Parser(const QByteArray &text)
    {
        QString all = QString::fromUtf8(text);
        if (all.startsWith(QChar(0xFEFF)))
            all.remove(0, 1);
        all.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        const QStringList lines = all.split(QLatin1Char('\n'));
        bool started = false;
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1String("---")) && (line.size() == 3 || line[3].isSpace())) {
                if (started) {
                    m_moreDocuments = true;
                    break; // the next document
                }
                started = true;
                const QString rest = line.mid(3).trimmed();
                if (!rest.isEmpty() && !rest.startsWith(QLatin1Char('#')))
                    m_lines << rest;
                continue;
            }
            if (line == QLatin1String("..."))
                break;
            if (line.startsWith(QLatin1Char('%')) && !started)
                continue; // a directive
            if (!started && isBlankLine(line))
                continue; // comments before "---" do not start the document
            started = true;
            m_lines << line;
        }
    }

    bool moreDocuments() const { return m_moreDocuments; }

    DataValue document()
    {
        skipBlank();
        if (m_at >= m_lines.size())
            return DataValue::null();
        const DataValue value = node(-1);
        skipBlank();
        if (m_at < m_lines.size())
            throw YamlError(YamlText::tr("Unexpected text."), m_at + 1);
        return value;
    }

private:
    void skipBlank()
    {
        while (m_at < m_lines.size() && isBlankLine(m_lines[m_at]))
            ++m_at;
    }

    // A node whose lines are indented more than `parent`.
    DataValue node(int parent)
    {
        skipBlank();
        if (m_at >= m_lines.size())
            return DataValue::null();
        const QString &line = m_lines[m_at];
        const int indent = indentOf(line);
        if (indent <= parent)
            return DataValue::null();
        const QString content = line.mid(indent);
        if (content.startsWith(QLatin1Char('-')) && (content.size() == 1 || content[1].isSpace()))
            return sequence(indent);
        if (keyColon(content) >= 0)
            return mapping(indent);
        // A value on its own lines: a flow collection, an alias, a scalar.
        ++m_at;
        return inlineValue(withoutComment(content), indent - 1);
    }

    DataValue sequence(int indent)
    {
        DataValue items = DataValue::array();
        while (true) {
            skipBlank();
            if (m_at >= m_lines.size())
                break;
            QString &line = m_lines[m_at];
            if (indentOf(line) != indent)
                break;
            const QString content = line.mid(indent);
            if (!(content.startsWith(QLatin1Char('-')) && (content.size() == 1 || content[1].isSpace())))
                break;
            QString rest = content.mid(1);
            const int restIndent = indent + 1 + indentOf(rest);
            rest = rest.trimmed();
            if (rest.isEmpty() || rest.startsWith(QLatin1Char('#'))) {
                ++m_at;
                items.items.push_back(node(indent));
                continue;
            }
            // "- key: value" or "- - x": the rest is a node at its own column.
            if (keyColon(rest) >= 0 || (rest.startsWith(QLatin1Char('-')) && (rest.size() == 1 || rest[1].isSpace()))) {
                line = QString(restIndent, QLatin1Char(' ')) + rest;
                items.items.push_back(node(indent));
                continue;
            }
            ++m_at;
            items.items.push_back(inlineValue(withoutComment(rest), indent));
        }
        return items;
    }

    DataValue mapping(int indent)
    {
        DataValue object = DataValue::object();
        while (true) {
            skipBlank();
            if (m_at >= m_lines.size())
                break;
            const QString line = m_lines[m_at];
            if (indentOf(line) != indent)
                break;
            const QString content = line.mid(indent);
            const qsizetype colon = keyColon(content);
            if (colon < 0) {
                if (content.startsWith(QLatin1Char('-')) && (content.size() == 1 || content[1].isSpace()))
                    break; // a sequence after "key:" at the same indent belongs to that key
                throw YamlError(YamlText::tr("Expected \"key: value\"."), m_at + 1);
            }
            QString key = content.left(colon).trimmed();
            if (key.startsWith(QLatin1Char('"')) || key.startsWith(QLatin1Char('\'')))
                key = unquote(key, m_at + 1);
            const QString rest = withoutComment(content.mid(colon + 1));
            ++m_at;
            DataValue value;
            if (rest.isEmpty()) {
                skipBlank();
                // The value: deeper lines, or a sequence at the same indent.
                if (m_at < m_lines.size() && indentOf(m_lines[m_at]) == indent) {
                    const QString next = m_lines[m_at].mid(indent);
                    value = next.startsWith(QLatin1Char('-')) && (next.size() == 1 || next[1].isSpace()) ? sequence(indent)
                                                                                                         : DataValue::null();
                } else {
                    value = node(indent);
                }
            } else {
                value = inlineValue(rest, indent);
            }
            if (key == QLatin1String("<<")) { // merge key: the keys of an alias (or a list of them)
                const std::vector<DataValue> sources = value.kind == DataValue::Kind::Array ? value.items : std::vector<DataValue>{value};
                for (const DataValue &source : sources) {
                    for (const auto &[name, merged] : source.members)
                        if (!object.member(name))
                            object.members.emplace_back(name, merged);
                }
                continue;
            }
            setMember(object, key, std::move(value));
        }
        return object;
    }

    // The value after "key:" or "- " (or on a line of its own); `indent` is that of its
    // key, so continuation lines must be deeper.
    DataValue inlineValue(QString rest, int indent)
    {
        QString anchor;
        if (rest.startsWith(QLatin1Char('&'))) {
            const qsizetype space = rest.indexOf(QLatin1Char(' '));
            anchor = rest.mid(1, space < 0 ? -1 : space - 1);
            rest = space < 0 ? QString() : rest.mid(space + 1).trimmed();
        }
        if (rest.startsWith(QLatin1String("!!")) || (rest.startsWith(QLatin1Char('!')) && rest.size() > 1 && rest[1] != QLatin1Char(' '))) {
            const qsizetype space = rest.indexOf(QLatin1Char(' '));
            rest = space < 0 ? QString() : rest.mid(space + 1).trimmed(); // tags are ignored
        }
        DataValue value;
        if (rest.isEmpty()) {
            skipBlank();
            value = node(indent);
        } else if (rest.startsWith(QLatin1Char('*'))) {
            const QString name = rest.mid(1).trimmed();
            if (!m_anchors.contains(name))
                throw YamlError(YamlText::tr("Unknown alias *%1.").arg(name), m_at);
            value = alias(name);
        } else if (rest.startsWith(QLatin1Char('|')) || rest.startsWith(QLatin1Char('>'))) {
            value = blockScalar(rest, indent);
        } else if (rest.startsWith(QLatin1Char('[')) || rest.startsWith(QLatin1Char('{'))) {
            // A flow collection may go on over the next lines.
            QString text = rest;
            while (!balanced(text) && m_at < m_lines.size())
                text += QLatin1Char(' ') + withoutComment(m_lines[m_at++]);
            qsizetype at = 0;
            value = flow(text, at);
        } else if (rest.startsWith(QLatin1Char('"')) || rest.startsWith(QLatin1Char('\''))) {
            QString text = rest;
            // A quoted scalar may go on over the next lines (folded with spaces).
            while (!closedQuote(text) && m_at < m_lines.size())
                text += QLatin1Char(' ') + m_lines[m_at++].trimmed();
            if (!closedQuote(text))
                throw YamlError(YamlText::tr("An unclosed quote."), m_at);
            value = DataValue::string(unquote(withoutComment(text), m_at));
        } else {
            // A plain scalar, continued by deeper lines.
            QString text = rest;
            while (m_at < m_lines.size() && !isBlankLine(m_lines[m_at]) && indentOf(m_lines[m_at]) > indent
                   && keyColon(m_lines[m_at].trimmed()) < 0
                   && !m_lines[m_at].trimmed().startsWith(QLatin1String("- ")))
                text += QLatin1Char(' ') + withoutComment(m_lines[m_at++]);
            value = plainScalar(text);
        }
        if (!anchor.isEmpty())
            m_anchors.insert(anchor, value);
        return value;
    }

    DataValue blockScalar(const QString &header, int indent)
    {
        const bool folded = header.startsWith(QLatin1Char('>'));
        const bool strip = header.contains(QLatin1Char('-'));
        const bool keep = header.contains(QLatin1Char('+'));
        QStringList lines;
        int blockIndent = -1;
        while (m_at < m_lines.size()) {
            const QString &line = m_lines[m_at];
            if (line.trimmed().isEmpty()) {
                lines << QString();
                ++m_at;
                continue;
            }
            const int lineIndent = indentOf(line);
            if (lineIndent <= indent)
                break;
            if (blockIndent < 0)
                blockIndent = lineIndent;
            if (lineIndent < blockIndent)
                break;
            lines << line.mid(blockIndent);
            ++m_at;
        }
        int trailing = 0;
        while (!lines.isEmpty() && lines.last().isEmpty()) {
            lines.removeLast();
            ++trailing;
        }
        QString text;
        if (folded) {
            // Lines are joined with spaces; an empty line is one line break, and more
            // indented lines keep their own lines.
            for (qsizetype i = 0; i < lines.size(); ++i) {
                if (lines[i].isEmpty()) {
                    text += QLatin1Char('\n');
                    continue;
                }
                if (i > 0 && !lines[i - 1].isEmpty())
                    text += lines[i].startsWith(QLatin1Char(' ')) || lines[i - 1].startsWith(QLatin1Char(' ')) ? QStringLiteral("\n")
                                                                                                             : QStringLiteral(" ");
                text += lines[i];
            }
        } else {
            text = lines.join(QLatin1Char('\n'));
        }
        if (!strip && !lines.isEmpty())
            text += QLatin1Char('\n');
        if (keep)
            text += QString(trailing, QLatin1Char('\n'));
        return DataValue::string(text);
    }

    static bool balanced(const QString &text)
    {
        int depth = 0;
        QChar quote;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const QChar c = text[i];
            if (!quote.isNull()) {
                if (c == QLatin1Char('\\') && quote == QLatin1Char('"'))
                    ++i;
                else if (c == quote)
                    quote = QChar();
                continue;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('\''))
                quote = c;
            else if (c == QLatin1Char('[') || c == QLatin1Char('{'))
                ++depth;
            else if (c == QLatin1Char(']') || c == QLatin1Char('}'))
                --depth;
        }
        return depth <= 0;
    }

    static bool closedQuote(const QString &text)
    {
        const QChar quote = text[0];
        for (qsizetype i = 1; i < text.size(); ++i) {
            if (text[i] == QLatin1Char('\\') && quote == QLatin1Char('"')) {
                ++i;
                continue;
            }
            if (text[i] == quote) {
                if (quote == QLatin1Char('\'') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\'')) {
                    ++i;
                    continue;
                }
                return true;
            }
        }
        return false;
    }

    DataValue flow(const QString &text, qsizetype &at)
    {
        const auto skip = [&] {
            while (at < text.size() && text[at].isSpace())
                ++at;
        };
        skip();
        if (at >= text.size())
            throw YamlError(YamlText::tr("An unclosed [ or {."), m_at);
        const QChar c = text[at];
        if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
            const bool map = c == QLatin1Char('{');
            const QChar close = map ? QLatin1Char('}') : QLatin1Char(']');
            ++at;
            DataValue array = DataValue::array();
            DataValue object = DataValue::object();
            while (true) {
                skip();
                if (at >= text.size())
                    throw YamlError(YamlText::tr("An unclosed [ or {."), m_at);
                if (text[at] == close) {
                    ++at;
                    break;
                }
                const qsizetype before = at;
                DataValue item = flowScalarOrCollection(text, at);
                skip();
                if (at < text.size() && text[at] == QLatin1Char(':')) { // key: value
                    ++at;
                    DataValue value = flowValueAfterColon(text, at, close);
                    if (map) {
                        setMember(object, item.text, std::move(value));
                    } else {
                        DataValue pair = DataValue::object();
                        pair.members.emplace_back(item.text, std::move(value));
                        array.items.push_back(std::move(pair));
                    }
                } else if (map) {
                    setMember(object, item.text, DataValue::null());
                } else {
                    array.items.push_back(std::move(item));
                }
                skip();
                if (at < text.size() && text[at] == QLatin1Char(','))
                    ++at;
                else if (at == before) // the other bracket ("[a }"): nothing read, it would never end
                    throw YamlError(YamlText::tr("An unclosed [ or {."), m_at);
            }
            return map ? object : array;
        }
        return flowScalarOrCollection(text, at);
    }

    DataValue flowValueAfterColon(const QString &text, qsizetype &at, QChar close)
    {
        while (at < text.size() && text[at].isSpace())
            ++at;
        if (at < text.size() && (text[at] == QLatin1Char(',') || text[at] == close))
            return DataValue::null();
        return flowScalarOrCollection(text, at);
    }

    DataValue flowScalarOrCollection(const QString &text, qsizetype &at)
    {
        while (at < text.size() && text[at].isSpace())
            ++at;
        if (at < text.size() && (text[at] == QLatin1Char('[') || text[at] == QLatin1Char('{')))
            return flow(text, at);
        if (at < text.size() && (text[at] == QLatin1Char('"') || text[at] == QLatin1Char('\''))) {
            const QChar quote = text[at];
            qsizetype end = at + 1;
            while (end < text.size()) {
                if (text[end] == QLatin1Char('\\') && quote == QLatin1Char('"')) {
                    end += 2;
                    continue;
                }
                if (text[end] == quote) {
                    if (quote == QLatin1Char('\'') && end + 1 < text.size() && text[end + 1] == QLatin1Char('\'')) {
                        end += 2;
                        continue;
                    }
                    break;
                }
                ++end;
            }
            const QString quoted = text.mid(at, end - at + 1);
            at = end + 1;
            return DataValue::string(unquote(quoted, m_at));
        }
        if (at < text.size() && text[at] == QLatin1Char('*')) {
            qsizetype end = at + 1;
            while (end < text.size() && !QStringLiteral(",]} ").contains(text[end]))
                ++end;
            const QString name = text.mid(at + 1, end - at - 1);
            at = end;
            return alias(name);
        }
        qsizetype end = at;
        while (end < text.size() && !QStringLiteral(",]}").contains(text[end])
               && !(text[end] == QLatin1Char(':') && (end + 1 >= text.size() || text[end + 1].isSpace() || QStringLiteral(",]}").contains(text[end + 1]))))
            ++end;
        const QString plain = text.mid(at, end - at);
        at = end;
        return plainScalar(plain);
    }

    QStringList m_lines;
    qsizetype m_at = 0;
    // An alias is a copy of its anchor's value. Aliases of lists of aliases grow
    // exponentially ("billion laughs": 1 KB of YAML, gigabytes of values), so all copies
    // together may hold at most kMaxAliasValues values.
    static constexpr qint64 kMaxAliasValues = 1'000'000;

    static qint64 valueCount(const DataValue &value, qint64 stop)
    {
        qint64 count = 1;
        for (const auto &member : value.members) {
            if (count >= stop)
                break;
            count += valueCount(member.second, stop - count);
        }
        for (const DataValue &item : value.items) {
            if (count >= stop)
                break;
            count += valueCount(item, stop - count);
        }
        return count;
    }

    DataValue alias(const QString &name)
    {
        const auto it = m_anchors.constFind(name);
        if (it == m_anchors.cend())
            return {};
        m_aliasValues += valueCount(*it, kMaxAliasValues - m_aliasValues + 1);
        if (m_aliasValues > kMaxAliasValues)
            throw YamlError(YamlText::tr("The aliases repeat too much data."), m_at);
        return *it;
    }

    QHash<QString, DataValue> m_anchors;
    qint64 m_aliasValues = 0;
    bool m_moreDocuments = false;
};

} // namespace detail

// Reads the first document of `text` (UTF-8). false and `error` ("YAML line 3: ...") for text
// it cannot read; `moreDocuments`: documents after the first were left out.
inline bool read(const QByteArray &text, DataValue &value, QString *error = nullptr, bool *moreDocuments = nullptr)
{
    try {
        detail::Parser parser(text);
        value = parser.document();
        if (moreDocuments)
            *moreDocuments = parser.moreDocuments();
        return true;
    } catch (const detail::YamlError &e) {
        if (error)
            *error = detail::YamlText::tr("YAML line %1: %2").arg(e.line).arg(e.text);
        value = DataValue::null();
        return false;
    }
}

// Does the text have comments (which a conversion leaves out)?
inline bool hasComments(const QByteArray &text)
{
    for (const QByteArray &line : text.split('\n')) {
        const QString content = QString::fromUtf8(line);
        if (detail::commentAt(content) >= 0)
            return true;
    }
    return false;
}

} // namespace YamlValue

} // namespace wplus
