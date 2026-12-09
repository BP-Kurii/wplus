#include "YamlData.h"

#include <wplus/YamlValue.h>

#include <QCoreApplication>
#include <QRegularExpression>

namespace wplus {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::YamlFormat)
};

// Can `text` be written without quotes and read back as the same text?
bool plainIsSafe(const QString &text)
{
    if (text.isEmpty() || text.front().isSpace() || text.back().isSpace())
        return false;
    if (QStringLiteral("-?:,[]{}#&*!|>'\"%@`").contains(text.front()))
        return false;
    for (const QChar c : text) {
        if (c.unicode() < 0x20 || c == QChar(0x7F))
            return false;
    }
    if (text.contains(QLatin1String(": ")) || text.contains(QLatin1String(" #")) || text.endsWith(QLatin1Char(':')))
        return false;
    // "yes", "on", "1.0", "null", "0x1F": they would become something else (also in other readers).
    static const QStringList words{QStringLiteral("yes"), QStringLiteral("no"), QStringLiteral("on"), QStringLiteral("off"),
                                   QStringLiteral("y"), QStringLiteral("n")};
    if (words.contains(text.toLower()))
        return false;
    const DataValue read = YamlValue::detail::plainScalar(text);
    return read.kind == DataValue::Kind::String && read.text == text;
}

QByteArray doubleQuoted(const QString &text)
{
    QByteArray out = "\"";
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c.unicode() < 0x20 || c == QChar(0x7F))
                out += "\\x" + QByteArray::number(c.unicode(), 16).rightJustified(2, '0');
            else
                out += QString(c).toUtf8();
        }
    }
    return out + '"';
}

QByteArray scalar(const DataValue &value)
{
    switch (value.kind) {
    case DataValue::Kind::Null:
        return "null";
    case DataValue::Kind::Bool:
    case DataValue::Kind::Number:
        return value.text.toUtf8();
    case DataValue::Kind::String:
        return plainIsSafe(value.text) ? value.text.toUtf8() : doubleQuoted(value.text);
    case DataValue::Kind::Object:
        return "{}";
    case DataValue::Kind::Array:
        return "[]";
    }
    return {};
}

bool isEmptyCollection(const DataValue &value)
{
    return (value.kind == DataValue::Kind::Object && value.members.empty())
           || (value.kind == DataValue::Kind::Array && value.items.empty());
}

// A text over several lines as a literal block ("|"), if it can be one.
bool asBlock(const DataValue &value)
{
    if (value.kind != DataValue::Kind::String || !value.text.contains(QLatin1Char('\n')))
        return false;
    for (const QChar c : value.text) {
        if ((c.unicode() < 0x20 && c != QLatin1Char('\n')) || c == QChar(0x7F))
            return false; // tabs, CR: quoted
    }
    const QString first = value.text.section(QLatin1Char('\n'), 0, 0);
    return !first.isEmpty() && !first.front().isSpace() && !value.text.endsWith(QLatin1String("\n\n"));
}

class Writer
{
public:
    explicit Writer(const DataWriteOptions &options)
        : m_options(options)
    {
    }

    // The lines of `value` below a key or a "- " at `prefix` (the indentation of its lines).
    void block(const DataValue &value, const QByteArray &prefix, QByteArray &out)
    {
        if (value.kind == DataValue::Kind::Object) {
            bool first = true;
            for (const auto &[key, member] : value.members) {
                if (!first)
                    out += prefix;
                first = false;
                out += scalar(DataValue::string(key)) + ':';
                after(member, prefix, out);
            }
        } else {
            bool first = true;
            for (const DataValue &item : value.items) {
                if (!first)
                    out += prefix;
                first = false;
                out += '-';
                if (item.isScalar() || isEmptyCollection(item) || asBlock(item)) {
                    after(item, prefix, out);
                } else { // "- key: value" with the rest of the entry aligned after "- "
                    out += ' ';
                    block(item, prefix + "  ", out);
                }
            }
        }
    }

private:
    // What follows "key:" or "-": a value on the line, a text block, or deeper lines.
    void after(const DataValue &value, const QByteArray &prefix, QByteArray &out)
    {
        if (asBlock(value)) {
            QString text = value.text;
            const bool newlineAtEnd = text.endsWith(QLatin1Char('\n'));
            if (newlineAtEnd)
                text.chop(1);
            out += newlineAtEnd ? " |" : " |-";
            for (const QString &line : text.split(QLatin1Char('\n'))) {
                out += m_options.newline;
                if (!line.isEmpty())
                    out += prefix + m_options.indent + line.toUtf8();
            }
            out += m_options.newline;
            return;
        }
        if (value.isScalar() || isEmptyCollection(value)) {
            out += ' ' + scalar(value) + m_options.newline;
            return;
        }
        const QByteArray inner = prefix + m_options.indent;
        out += m_options.newline + inner;
        block(value, inner, out);
    }

    const DataWriteOptions &m_options;
};

} // namespace

QByteArray YamlDataConverter::scalarText(const QString &text)
{
    return scalar(DataValue::string(text));
}

bool YamlDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const
{
    const QByteArray bytes = text.toByteArray();
    bool moreDocuments = false;
    if (!YamlValue::read(bytes, value, &error, &moreDocuments))
        return false;
    if (YamlValue::hasComments(bytes))
        notes << Text::tr("Comments were left out.");
    if (moreDocuments)
        notes << Text::tr("Only the first YAML document (up to the next \"---\") was converted.");
    static const QRegularExpression anchor(QStringLiteral("(?:^|[\\s\\[{,:-])&[^\\s,\\]}]+"));
    if (anchor.match(QString::fromUtf8(bytes)).hasMatch())
        notes << Text::tr("Anchors and aliases (&, *) were replaced by their values.");
    return true;
}

bool YamlDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &,
                              QString &) const
{
    text.clear();
    if (value.isScalar() || isEmptyCollection(value)) {
        text = scalar(value) + options.newline;
        return true;
    }
    Writer(options).block(value, QByteArray(), text);
    return true;
}

} // namespace wplus
