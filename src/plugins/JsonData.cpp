#include "JsonData.h"

#include <QCoreApplication>

namespace wplus {

namespace {

constexpr int kMaxDepth = 1000;

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::JsonFormat)
};

class Reader
{
public:
    explicit Reader(QByteArrayView text)
        : m_text(text)
    {
    }

    bool read(DataValue &value, QString &error)
    {
        if (m_text.startsWith("\xEF\xBB\xBF"))
            m_at = 3;
        if (!parse(value, 0) || (skip(), m_at < m_text.size() && fail(Text::tr("Unexpected text after the value.")))) {
            error = Text::tr("JSON line %1: %2").arg(line()).arg(m_error);
            return false;
        }
        return true;
    }
    bool hadComments() const { return m_comments; }

private:
    bool fail(const QString &message)
    {
        if (m_error.isEmpty())
            m_error = message;
        return false;
    }
    int line() const { return int(m_text.first(std::min<qsizetype>(m_at, m_text.size())).count('\n')) + 1; }

    // White space and comments (// and /* */, as in JSONC).
    void skip()
    {
        while (m_at < m_text.size()) {
            const char c = m_text[m_at];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_at;
            } else if (c == '/' && m_at + 1 < m_text.size() && m_text[m_at + 1] == '/') {
                m_comments = true;
                while (m_at < m_text.size() && m_text[m_at] != '\n')
                    ++m_at;
            } else if (c == '/' && m_at + 1 < m_text.size() && m_text[m_at + 1] == '*') {
                m_comments = true;
                const qsizetype end = QByteArrayView(m_text).indexOf("*/", m_at + 2);
                m_at = end < 0 ? m_text.size() : end + 2;
            } else {
                break;
            }
        }
    }

    bool parse(DataValue &value, int depth)
    {
        if (depth > kMaxDepth)
            return fail(Text::tr("The data is nested too deeply."));
        skip();
        if (m_at >= m_text.size())
            return fail(Text::tr("A value is missing."));
        const char c = m_text[m_at];
        if (c == '{' || c == '[') {
            const bool object = c == '{';
            const char close = object ? '}' : ']';
            value = object ? DataValue::object() : DataValue::array();
            ++m_at;
            while (true) {
                skip();
                if (m_at < m_text.size() && m_text[m_at] == close) { // also after a trailing comma
                    ++m_at;
                    return true;
                }
                if (object) {
                    QString key;
                    if (m_at >= m_text.size() || m_text[m_at] != '"' || !string(key))
                        return fail(Text::tr("A key in quotes is missing."));
                    skip();
                    if (m_at >= m_text.size() || m_text[m_at] != ':')
                        return fail(Text::tr("A colon is missing."));
                    ++m_at;
                    DataValue member;
                    if (!parse(member, depth + 1))
                        return false;
                    value.members.emplace_back(key, std::move(member));
                } else {
                    DataValue item;
                    if (!parse(item, depth + 1))
                        return false;
                    value.items.push_back(std::move(item));
                }
                skip();
                if (m_at < m_text.size() && m_text[m_at] == ',') {
                    ++m_at;
                    continue;
                }
                if (m_at < m_text.size() && m_text[m_at] == close) {
                    ++m_at;
                    return true;
                }
                return fail(object ? Text::tr("A comma or } is missing.") : Text::tr("A comma or ] is missing."));
            }
        }
        if (c == '"') {
            QString text;
            if (!string(text))
                return false;
            value = DataValue::string(text);
            return true;
        }
        qsizetype end = m_at;
        while (end < m_text.size() && QByteArrayView("+-.0123456789eEtruefalsn").contains(m_text[end]))
            ++end;
        const QByteArrayView word = m_text.sliced(m_at, end - m_at);
        if (word == "true" || word == "false") {
            value = DataValue::boolean(word == "true");
        } else if (word == "null") {
            value = DataValue::null();
        } else if (const QString number = QString::fromLatin1(word); isJsonNumber(number)) {
            value = DataValue::number(number);
        } else {
            return fail(Text::tr("This is no JSON value."));
        }
        m_at = end;
        return true;
    }

    bool string(QString &out)
    {
        ++m_at; // the opening quote
        QByteArray bytes;
        while (m_at < m_text.size()) {
            const char c = m_text[m_at++];
            if (c == '"') {
                out = QString::fromUtf8(bytes);
                return true;
            }
            if (c != '\\') {
                bytes += c;
                continue;
            }
            if (m_at >= m_text.size())
                break;
            const char e = m_text[m_at++];
            switch (e) {
            case 'n': bytes += '\n'; break;
            case 't': bytes += '\t'; break;
            case 'r': bytes += '\r'; break;
            case 'b': bytes += '\b'; break;
            case 'f': bytes += '\f'; break;
            case 'u': {
                bool ok = false;
                char32_t code = QByteArray(m_text.sliced(m_at, std::min<qsizetype>(4, m_text.size() - m_at))).toUInt(&ok, 16);
                if (!ok)
                    return fail(Text::tr("A bad escape sequence."));
                m_at += 4;
                // A surrogate pair: 😀.
                if (code >= 0xD800 && code < 0xDC00 && m_at + 6 <= m_text.size() && m_text[m_at] == '\\' && m_text[m_at + 1] == 'u') {
                    const char32_t low = QByteArray(m_text.sliced(m_at + 2, 4)).toUInt(&ok, 16);
                    if (ok && low >= 0xDC00 && low < 0xE000) {
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                        m_at += 6;
                    }
                }
                bytes += QString::fromUcs4(&code, 1).toUtf8();
                break;
            }
            default: bytes += e; // \" \\ \/
            }
        }
        return fail(Text::tr("A closing quote is missing."));
    }

    QByteArrayView m_text;
    qsizetype m_at = 0;
    QString m_error;
    bool m_comments = false;
};

void writeValue(const DataValue &value, const DataWriteOptions &options, const QByteArray &prefix, QByteArray &out)
{
    switch (value.kind) {
    case DataValue::Kind::Null:
        out += "null";
        return;
    case DataValue::Kind::Bool:
    case DataValue::Kind::Number:
        out += value.text.toUtf8();
        return;
    case DataValue::Kind::String:
        out += JsonDataConverter::quoted(value.text);
        return;
    case DataValue::Kind::Object:
    case DataValue::Kind::Array: {
        const bool object = value.kind == DataValue::Kind::Object;
        const size_t count = object ? value.members.size() : value.items.size();
        if (count == 0) {
            out += object ? "{}" : "[]";
            return;
        }
        const QByteArray inner = prefix + options.indent;
        out += object ? '{' : '[';
        for (size_t i = 0; i < count; ++i) {
            out += (i ? "," : "") + options.newline + inner;
            if (object) {
                out += JsonDataConverter::quoted(value.members[i].first) + ": ";
                writeValue(value.members[i].second, options, inner, out);
            } else {
                writeValue(value.items[i], options, inner, out);
            }
        }
        out += options.newline + prefix + (object ? '}' : ']');
        return;
    }
    }
}

} // namespace

QByteArray JsonDataConverter::quoted(const QString &text)
{
    QByteArray out = "\"";
    for (const char c : text.toUtf8()) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
            if (uchar(c) < 0x20)
                out += "\\u00" + QByteArray::number(uchar(c), 16).rightJustified(2, '0');
            else
                out += c;
        }
    }
    return out + '"';
}

bool JsonDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const
{
    Reader reader(text);
    if (!reader.read(value, error))
        return false;
    if (reader.hadComments())
        notes << Text::tr("Comments were left out.");
    return true;
}

bool JsonDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &,
                              QString &) const
{
    text.clear();
    writeValue(value, options, QByteArray(), text);
    text += options.newline;
    return true;
}

} // namespace wplus
