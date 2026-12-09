#include "core/Reformat.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>

#include <algorithm>
#include <memory>
#include <vector>

namespace wplus {

namespace {

class ReformatText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Reformat)
};

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// ---------------------------------------------------------------- JSON tokens

struct JsonToken
{
    enum class Kind { Open, Close, Comma, Colon, Value, LineComment, BlockComment };
    Kind kind;
    QByteArrayView text;
};

bool tokenizeJson(QByteArrayView text, std::vector<JsonToken> &tokens, QString *error)
{
    qsizetype i = 0;
    if (text.startsWith("\xEF\xBB\xBF"))
        i = 3;
    int depth = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (isSpace(c)) {
            ++i;
            continue;
        }
        if (c == '{' || c == '[') {
            tokens.push_back({JsonToken::Kind::Open, text.sliced(i, 1)});
            ++depth;
            ++i;
        } else if (c == '}' || c == ']') {
            if (--depth < 0) {
                *error = ReformatText::tr("A closing %1 without an opening bracket.").arg(QLatin1Char(c));
                return false;
            }
            tokens.push_back({JsonToken::Kind::Close, text.sliced(i, 1)});
            ++i;
        } else if (c == ',') {
            tokens.push_back({JsonToken::Kind::Comma, text.sliced(i, 1)});
            ++i;
        } else if (c == ':') {
            tokens.push_back({JsonToken::Kind::Colon, text.sliced(i, 1)});
            ++i;
        } else if (c == '"' || c == '\'') {
            qsizetype j = i + 1;
            while (j < text.size() && text[j] != c) {
                if (text[j] == '\\')
                    ++j;
                else if (text[j] == '\n')
                    break;
                ++j;
            }
            if (j >= text.size() || text[j] != c) {
                *error = ReformatText::tr("A string is not closed.");
                return false;
            }
            tokens.push_back({JsonToken::Kind::Value, text.sliced(i, j - i + 1)});
            i = j + 1;
        } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            qsizetype j = i;
            while (j < text.size() && text[j] != '\n' && text[j] != '\r')
                ++j;
            tokens.push_back({JsonToken::Kind::LineComment, text.sliced(i, j - i)});
            i = j;
        } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            const qsizetype end = text.indexOf("*/", i + 2);
            if (end < 0) {
                *error = ReformatText::tr("A comment is not closed.");
                return false;
            }
            tokens.push_back({JsonToken::Kind::BlockComment, text.sliced(i, end + 2 - i)});
            i = end + 2;
        } else {
            // A number, true, false, null (or anything else up to the next separator).
            qsizetype j = i;
            while (j < text.size() && !isSpace(text[j]) && !QByteArrayView("{}[],:\"'/").contains(text[j]))
                ++j;
            if (j == i)
                ++j;
            tokens.push_back({JsonToken::Kind::Value, text.sliced(i, j - i)});
            i = j;
        }
    }
    if (depth != 0) {
        *error = ReformatText::tr("A bracket is not closed.");
        return false;
    }
    return true;
}

QByteArray printTokens(const std::vector<JsonToken> &tokens, const Reformat::Options &o)
{
    QByteArray out;
    out.reserve(qsizetype(tokens.size()) * 8);
    int depth = 0;
    const auto newline = [&] {
        out += o.newline;
        for (int d = 0; d < depth; ++d)
            out += o.indent;
    };
    const bool pretty = o.style == Reformat::Style::Pretty;
    for (size_t k = 0; k < tokens.size(); ++k) {
        const JsonToken &t = tokens[k];
        const bool nextCloses = k + 1 < tokens.size() && tokens[k + 1].kind == JsonToken::Kind::Close;
        switch (t.kind) {
        case JsonToken::Kind::Open:
            out += t.text;
            ++depth;
            if (pretty && !nextCloses) // "{}" and "[]" stay together
                newline();
            break;
        case JsonToken::Kind::Close:
            --depth;
            if (pretty && k > 0 && tokens[k - 1].kind != JsonToken::Kind::Open)
                newline();
            out += t.text;
            break;
        case JsonToken::Kind::Comma:
            out += ',';
            if (pretty)
                newline();
            break;
        case JsonToken::Kind::Colon:
            out += pretty ? ": " : ":";
            break;
        case JsonToken::Kind::Value:
            out += t.text;
            break;
        case JsonToken::Kind::LineComment:
            if (pretty && !out.isEmpty() && !out.endsWith(o.indent) && !out.endsWith(o.newline))
                out += ' ';
            out += t.text;
            if (k + 1 < tokens.size() && !nextCloses)
                newline();
            break;
        case JsonToken::Kind::BlockComment:
            out += t.text;
            if (pretty && k + 1 < tokens.size() && !nextCloses && tokens[k + 1].kind != JsonToken::Kind::Comma)
                newline();
            break;
        }
    }
    if (pretty)
        out += o.newline;
    return out;
}

// ---------------------------------------------------------------- JSON tree (sorted keys)

struct JsonNode
{
    enum class Kind { Object, Array, Scalar };
    Kind kind = Kind::Scalar;
    QByteArrayView scalar;
    std::vector<std::pair<QByteArrayView, std::unique_ptr<JsonNode>>> members; // objects (raw key)
    std::vector<std::unique_ptr<JsonNode>> items;                                  // arrays
};

std::unique_ptr<JsonNode> parseNode(const std::vector<JsonToken> &tokens, size_t &k, QString *error)
{
    if (k >= tokens.size()) {
        *error = ReformatText::tr("A value is missing.");
        return nullptr;
    }
    auto node = std::make_unique<JsonNode>();
    const JsonToken &t = tokens[k++];
    if (t.kind == JsonToken::Kind::Value) {
        node->scalar = t.text;
        return node;
    }
    if (t.kind != JsonToken::Kind::Open) {
        *error = ReformatText::tr("A value is missing.");
        return nullptr;
    }
    const bool object = t.text == "{";
    node->kind = object ? JsonNode::Kind::Object : JsonNode::Kind::Array;
    while (k < tokens.size() && tokens[k].kind != JsonToken::Kind::Close) {
        if (object) {
            if (tokens[k].kind != JsonToken::Kind::Value || k + 1 >= tokens.size() || tokens[k + 1].kind != JsonToken::Kind::Colon) {
                *error = ReformatText::tr("Expected \"key\": value.");
                return nullptr;
            }
            const QByteArrayView key = tokens[k].text;
            k += 2;
            auto value = parseNode(tokens, k, error);
            if (!value)
                return nullptr;
            node->members.emplace_back(key, std::move(value));
        } else {
            auto value = parseNode(tokens, k, error);
            if (!value)
                return nullptr;
            node->items.push_back(std::move(value));
        }
        if (k < tokens.size() && tokens[k].kind == JsonToken::Kind::Comma)
            ++k;
    }
    ++k; // the closing bracket
    return node;
}

void sortNode(JsonNode &node)
{
    // Keys by their decoded text ("ä" and "ä" sort alike).
    const auto decoded = [](QByteArrayView raw) {
        const QJsonDocument d = QJsonDocument::fromJson("[" + raw.toByteArray() + "]");
        return d.isArray() ? d.array().at(0).toString() : QString::fromUtf8(raw);
    };
    std::stable_sort(node.members.begin(), node.members.end(),
                     [&](const auto &a, const auto &b) { return decoded(a.first) < decoded(b.first); });
    for (auto &member : node.members)
        sortNode(*member.second);
    for (auto &item : node.items)
        sortNode(*item);
}

void flatten(const JsonNode &node, std::vector<JsonToken> &out)
{
    static const QByteArray open[] = {"{", "["}, close[] = {"}", "]"}, comma = ",", colon = ":";
    if (node.kind == JsonNode::Kind::Scalar) {
        out.push_back({JsonToken::Kind::Value, node.scalar});
        return;
    }
    const int i = node.kind == JsonNode::Kind::Object ? 0 : 1;
    out.push_back({JsonToken::Kind::Open, open[i]});
    bool first = true;
    if (node.kind == JsonNode::Kind::Object) {
        for (const auto &[key, value] : node.members) {
            if (!first)
                out.push_back({JsonToken::Kind::Comma, comma});
            first = false;
            out.push_back({JsonToken::Kind::Value, key});
            out.push_back({JsonToken::Kind::Colon, colon});
            flatten(*value, out);
        }
    } else {
        for (const auto &item : node.items) {
            if (!first)
                out.push_back({JsonToken::Kind::Comma, comma});
            first = false;
            flatten(*item, out);
        }
    }
    out.push_back({JsonToken::Kind::Close, close[i]});
}

// ---------------------------------------------------------------- XML tokens

struct XmlToken
{
    enum class Kind { Start, End, Empty, Text, Other }; // Other: comment, CDATA, PI, DOCTYPE
    Kind kind;
    QByteArrayView text;
};

bool tokenizeXml(QByteArrayView text, std::vector<XmlToken> &tokens, QString *error)
{
    qsizetype i = 0;
    if (text.startsWith("\xEF\xBB\xBF"))
        i = 3;
    int depth = 0;
    while (i < text.size()) {
        if (text[i] != '<') {
            const qsizetype end = text.indexOf('<', i);
            const qsizetype stop = end < 0 ? text.size() : end;
            tokens.push_back({XmlToken::Kind::Text, text.sliced(i, stop - i)});
            i = stop;
            continue;
        }
        const auto until = [&](QByteArrayView terminator, XmlToken::Kind kind) {
            const qsizetype end = text.indexOf(terminator, i);
            if (end < 0)
                return false;
            tokens.push_back({kind, text.sliced(i, end + terminator.size() - i)});
            i = end + terminator.size();
            return true;
        };
        bool ok = true;
        if (text.sliced(i).startsWith("<!--"))
            ok = until("-->", XmlToken::Kind::Other);
        else if (text.sliced(i).startsWith("<![CDATA["))
            ok = until("]]>", XmlToken::Kind::Other);
        else if (text.sliced(i).startsWith("<?"))
            ok = until("?>", XmlToken::Kind::Other);
        else if (text.sliced(i).startsWith("<!")) {
            // DOCTYPE, possibly with an internal subset [ ... ].
            qsizetype j = i + 2;
            int brackets = 0;
            while (j < text.size() && (text[j] != '>' || brackets > 0)) {
                if (text[j] == '[')
                    ++brackets;
                else if (text[j] == ']')
                    --brackets;
                ++j;
            }
            ok = j < text.size();
            if (ok) {
                tokens.push_back({XmlToken::Kind::Other, text.sliced(i, j + 1 - i)});
                i = j + 1;
            }
        } else {
            // A tag: quotes in attribute values may hold ">".
            qsizetype j = i + 1;
            char quote = 0;
            while (j < text.size() && (quote || text[j] != '>')) {
                if (quote && text[j] == quote)
                    quote = 0;
                else if (!quote && (text[j] == '"' || text[j] == '\''))
                    quote = text[j];
                ++j;
            }
            ok = j < text.size();
            if (ok) {
                const QByteArrayView tag = text.sliced(i, j + 1 - i);
                XmlToken::Kind kind = XmlToken::Kind::Start;
                if (tag.startsWith("</")) {
                    kind = XmlToken::Kind::End;
                    --depth;
                } else if (tag.endsWith("/>")) {
                    kind = XmlToken::Kind::Empty;
                } else {
                    ++depth;
                }
                if (depth < 0) {
                    *error = ReformatText::tr("An end tag without a start tag.");
                    return false;
                }
                tokens.push_back({kind, tag});
                i = j + 1;
            }
        }
        if (!ok) {
            *error = ReformatText::tr("A tag or comment is not closed.");
            return false;
        }
    }
    if (depth != 0) {
        *error = ReformatText::tr("An element is not closed.");
        return false;
    }
    return true;
}

bool blank(QByteArrayView text)
{
    return std::all_of(text.begin(), text.end(), isSpace);
}

QByteArrayView trimmed(QByteArrayView text)
{
    qsizetype a = 0;
    qsizetype b = text.size();
    while (a < b && isSpace(text[a]))
        ++a;
    while (b > a && isSpace(text[b - 1]))
        --b;
    return text.sliced(a, b - a);
}

} // namespace

namespace Reformat {

Result json(QByteArrayView text, const Options &options)
{
    Result result;
    if (text.size() > kMaxBytes) {
        result.error = ReformatText::tr("The document is larger than %1 MB.").arg(kMaxBytes / (1024 * 1024));
        return result;
    }
    std::vector<JsonToken> tokens;
    if (!tokenizeJson(text, tokens, &result.error))
        return result;
    if (options.sortKeys) {
        std::vector<JsonToken> plain;
        for (const JsonToken &t : tokens)
            if (t.kind != JsonToken::Kind::LineComment && t.kind != JsonToken::Kind::BlockComment)
                plain.push_back(t);
        size_t k = 0;
        std::unique_ptr<JsonNode> root = parseNode(plain, k, &result.error);
        if (!root)
            return result;
        sortNode(*root);
        tokens.clear();
        flatten(*root, tokens); // views into `text` and static strings
        result.text = printTokens(tokens, options);
        result.ok = true;
        return result;
    }
    if (options.style == Style::Compact)
        for (const JsonToken &t : tokens)
            if (t.kind == JsonToken::Kind::LineComment) {
                result.error = ReformatText::tr("The text has // comments; on one line they would hide the rest.");
                return result;
            }
    result.text = printTokens(tokens, options);
    result.ok = true;
    return result;
}

Result xml(QByteArrayView text, const Options &options)
{
    Result result;
    if (text.size() > kMaxBytes) {
        result.error = ReformatText::tr("The document is larger than %1 MB.").arg(kMaxBytes / (1024 * 1024));
        return result;
    }
    std::vector<XmlToken> tokens;
    if (!tokenizeXml(text, tokens, &result.error))
        return result;
    // White space between tags goes; text keeps its bytes (pretty: without the white
    // space around it).
    std::vector<XmlToken> kept;
    for (const XmlToken &t : tokens)
        if (t.kind != XmlToken::Kind::Text || !blank(t.text))
            kept.push_back(t);
    QByteArray out;
    if (options.style == Style::Compact) {
        for (const XmlToken &t : kept)
            out += t.text;
        result.text = out;
        result.ok = true;
        return result;
    }
    int depth = 0;
    const auto line = [&](QByteArrayView piece) {
        if (!out.isEmpty())
            out += options.newline;
        for (int d = 0; d < depth; ++d)
            out += options.indent;
        out += piece;
    };
    for (size_t k = 0; k < kept.size(); ++k) {
        const XmlToken &t = kept[k];
        switch (t.kind) {
        case XmlToken::Kind::Start:
            // <a>text</a> stays on one line.
            if (k + 2 < kept.size() && kept[k + 1].kind == XmlToken::Kind::Text && kept[k + 2].kind == XmlToken::Kind::End) {
                line(t.text);
                out += trimmed(kept[k + 1].text);
                out += kept[k + 2].text;
                k += 2;
            } else if (k + 1 < kept.size() && kept[k + 1].kind == XmlToken::Kind::End) {
                line(t.text);
                out += kept[k + 1].text;
                k += 1;
            } else {
                line(t.text);
                ++depth;
            }
            break;
        case XmlToken::Kind::End:
            --depth;
            line(t.text);
            break;
        case XmlToken::Kind::Text:
            line(trimmed(t.text));
            break;
        default:
            line(t.text);
            break;
        }
    }
    out += options.newline;
    result.text = out;
    result.ok = true;
    return result;
}

bool supports(const QString &formatId)
{
    return supportsCompact(formatId) || formatId == QLatin1String("pseudoc");
}

bool supportsCompact(const QString &formatId)
{
    return formatId == QLatin1String("json") || formatId == QLatin1String("xml");
}

Result byFormat(const QString &formatId, QByteArrayView text, const Options &options)
{
    if (formatId == QLatin1String("json"))
        return json(text, options);
    if (formatId == QLatin1String("xml"))
        return xml(text, options);
    if (formatId == QLatin1String("pseudoc"))
        return pseudoC(text, options);
    Result result;
    result.error = ReformatText::tr("Only JSON and XML can be reformatted.");
    return result;
}

} // namespace Reformat

} // namespace wplus
