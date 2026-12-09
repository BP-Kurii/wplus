#include "editor/StructureValues.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace wplus::StructureValues {

namespace {

bool isBlank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

QString decoded(QByteArrayView bytes, const Decode &decode)
{
    return decode ? decode(bytes) : QString::fromUtf8(bytes);
}

} // namespace

std::pair<qint64, qint64> valueRange(const StructureNode &s, QByteArrayView text)
{
    qint64 start = s.start;
    qint64 end = std::min<qint64>(s.end, text.size());
    if (s.nameStart >= s.start && s.nameStart < s.end) {
        qint64 p = s.nameStart + s.nameLength;
        if (p < end && (text[p] == '"' || text[p] == '\''))
            ++p; // the quote around a key
        while (p < end && (text[p] == ' ' || text[p] == '\t'))
            ++p;
        if (p < end && (text[p] == ':' || text[p] == '='))
            ++p;
        while (p < end && (text[p] == ' ' || text[p] == '\t'))
            ++p;
        start = p;
    } else if (s.nameStart < 0 && start + 1 < end && text[start] == '-' && (text[start + 1] == ' ' || text[start + 1] == '\t')) {
        start += 2; // a YAML list item "- value"
        while (start < end && (text[start] == ' ' || text[start] == '\t'))
            ++start;
    }
    while (end > start && (isBlank(text[end - 1]) || text[end - 1] == ','))
        --end;
    return {start, end};
}

// &amp; &lt; &gt; &quot; &apos; &#n; &#xh;
QString decodeEntities(const QString &text)
{
    if (!text.contains(QLatin1Char('&')))
        return text;
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == QLatin1Char('&')) {
            const qsizetype semicolon = text.indexOf(QLatin1Char(';'), i);
            if (semicolon > i && semicolon - i <= 10) {
                const QStringView entity = QStringView(text).mid(i + 1, semicolon - i - 1);
                QString replacement;
                if (entity == u"amp")
                    replacement = QStringLiteral("&");
                else if (entity == u"lt")
                    replacement = QStringLiteral("<");
                else if (entity == u"gt")
                    replacement = QStringLiteral(">");
                else if (entity == u"quot")
                    replacement = QStringLiteral("\"");
                else if (entity == u"apos")
                    replacement = QStringLiteral("'");
                else if (entity.startsWith(u'#')) {
                    bool ok = false;
                    const uint code = entity.size() > 1 && (entity[1] == u'x' || entity[1] == u'X') ? entity.mid(2).toUInt(&ok, 16)
                                                                                                  : entity.mid(1).toUInt(&ok, 10);
                    if (ok && code > 0 && code <= 0x10FFFF) {
                        const char32_t c = char32_t(code);
                        replacement = QString::fromUcs4(&c, 1);
                    }
                }
                if (!replacement.isNull()) {
                    out += replacement;
                    i = semicolon;
                    continue;
                }
            }
        }
        out += text[i];
    }
    return out;
}

std::optional<QString> unquoted(const QString &text)
{
    if (text.size() < 2 || text.back() != text.front())
        return std::nullopt;
    if (text.front() == QLatin1Char('"')) {
        if (!text.contains(QLatin1Char('\\')))
            return text.mid(1, text.size() - 2);
        const QJsonDocument document = QJsonDocument::fromJson(QByteArray("[") + text.toUtf8() + ']');
        if (document.isArray() && document.array().size() == 1 && document.array().first().isString())
            return document.array().first().toString();
        return text.mid(1, text.size() - 2);
    }
    if (text.front() == QLatin1Char('\''))
        return text.mid(1, text.size() - 2).replace(QStringLiteral("''"), QStringLiteral("'"));
    return std::nullopt;
}

ValuePath::Literal scalarValue(const StructureNode &node, QByteArrayView text, bool yaml, const Decode &decode)
{
    using ValuePath::Literal;
    const auto [start, end] = valueRange(node, text);
    const QString raw = decoded(text.mid(start, end - start), decode).trimmed();
    if (const auto quoted = unquoted(raw))
        return {Literal::Type::String, *quoted, 0};
    if (yaml) {
        if (raw.isEmpty() || raw == QLatin1String("~") || raw == QLatin1String("Null") || raw == QLatin1String("NULL"))
            return {Literal::Type::Null, {}, 0};
        if (raw == QLatin1String("True") || raw == QLatin1String("TRUE"))
            return {Literal::Type::Bool, QStringLiteral("true"), 1};
        if (raw == QLatin1String("False") || raw == QLatin1String("FALSE"))
            return {Literal::Type::Bool, QStringLiteral("false"), 0};
        if (raw.startsWith(QLatin1Char('|')) || raw.startsWith(QLatin1Char('>')))
            return {Literal::Type::String, raw, 0}; // a text block
    }
    return ValuePath::plainValue(raw);
}

QString key(const StructureNode &node, QByteArrayView text, const Decode &decode)
{
    if (node.nameStart < 0 || node.nameStart + node.nameLength > text.size())
        return {};
    const QString raw = decoded(text.mid(node.nameStart, node.nameLength), decode);
    if (raw.contains(QLatin1Char('\\'))) {
        if (const auto value = unquoted(QLatin1Char('"') + raw + QLatin1Char('"')))
            return *value;
    }
    return raw;
}

std::pair<qint64, qint64> elementContent(const std::vector<StructureNode> &nodes, const StructureChildren &children,
                                         QByteArrayView text, int index)
{
    const StructureNode &s = nodes[size_t(index)];
    const qint64 limit = std::min<qint64>(s.end, text.size());
    qint64 p = std::max<qint64>(s.start, s.nameStart + s.nameLength);
    for (const int *child = children.begin(index); child != children.end(index); ++child) {
        const StructureNode &c = nodes[size_t(*child)];
        if (c.kind == StructureNode::Kind::Scalar)
            p = std::max(p, c.end); // the attributes
    }
    char quote = 0;
    while (p < limit && (quote || text[p] != '>')) {
        if (quote && text[p] == quote)
            quote = 0;
        else if (!quote && (text[p] == '"' || text[p] == '\''))
            quote = text[p];
        ++p;
    }
    if (p >= limit || (p > s.start && text[p - 1] == '/'))
        return {limit, limit}; // <empty/>
    const qint64 start = p + 1;
    qint64 end = limit;
    if (s.closed) {
        const QByteArrayView inside = text.mid(start, limit - start);
        if (const qsizetype close = inside.lastIndexOf("</"); close >= 0)
            end = start + close;
    }
    return {start, std::max(start, end)};
}

QString ownText(const std::vector<StructureNode> &nodes, const StructureChildren &children, QByteArrayView text, int index,
                const Decode &decode)
{
    const auto [start, end] = elementContent(nodes, children, text, index);
    QByteArray bytes;
    qint64 p = start;
    const auto skipTo = [&](qint64 to) { p = std::max(p, std::min(to, end)); };
    for (const int *child = children.begin(index); child != children.end(index); ++child) {
        const StructureNode &c = nodes[size_t(*child)];
        if (c.kind == StructureNode::Kind::Scalar || c.start < p)
            continue;
        bytes += text.mid(p, std::min<qint64>(c.start, end) - p);
        skipTo(c.end);
    }
    bytes += text.mid(p, std::max<qint64>(0, end - p));
    // Comments and processing instructions are no text; CDATA is.
    QByteArray out;
    for (qsizetype i = 0; i < bytes.size();) {
        if (bytes.mid(i, 4) == "<!--") {
            const qsizetype close = bytes.indexOf("-->", i + 4);
            i = close < 0 ? bytes.size() : close + 3;
        } else if (bytes.mid(i, 2) == "<?") {
            const qsizetype close = bytes.indexOf("?>", i + 2);
            i = close < 0 ? bytes.size() : close + 2;
        } else if (bytes.mid(i, 9) == "<![CDATA[") {
            const qsizetype close = bytes.indexOf("]]>", i + 9);
            out += bytes.mid(i + 9, (close < 0 ? bytes.size() : close) - i - 9);
            i = close < 0 ? bytes.size() : close + 3;
        } else {
            out += bytes[i++];
        }
    }
    return decodeEntities(decoded(out, decode));
}

} // namespace wplus::StructureValues
