#include "HttpHeadersPlugin.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::HttpHeadersFormat", text);
}

qsizetype trimEnd(QByteArrayView line, qsizetype end)
{
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r'))
        --end;
    return end;
}

qsizetype skipBlanks(QByteArrayView line, qsizetype i)
{
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    return i;
}

// RFC 9110 token characters (header names, methods).
bool isTokenChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || QByteArrayView("!#$%&'*+-.^_`|~").contains(c);
}

const QRegularExpression &statusLine()
{
    static const QRegularExpression pattern(QStringLiteral("^(HTTP/\\d(?:\\.\\d)?)\\s+(\\d{3})(?:\\s+(.*))?$"));
    return pattern;
}

const QRegularExpression &requestLine()
{
    static const QRegularExpression pattern(QStringLiteral("^([A-Z][A-Z-]*)\\s+(\\S+)(?:\\s+(HTTP/\\d(?:\\.\\d)?))?$"));
    return pattern;
}

// "Name: value": the colon, or -1.
qsizetype headerColon(QByteArrayView line)
{
    const qsizetype colon = line.indexOf(':');
    if (colon <= 0)
        return -1;
    for (qsizetype i = 0; i < colon; ++i)
        if (!isTokenChar(line[i]))
            return -1;
    return colon;
}

// Tokens of a header value: parameters (name=value) and separators.
void valueTokens(QByteArrayView line, qsizetype start, qsizetype end, std::vector<Token> &tokens)
{
    qsizetype part = start;
    bool quoted = false;
    const auto flush = [&](qsizetype until) {
        qsizetype s = skipBlanks(line, part);
        const qsizetype e = trimEnd(line, until);
        if (s >= e)
            return;
        const QByteArrayView text = line.sliced(s, e - s);
        const qsizetype equals = text.indexOf('=');
        if (equals > 0 && !text.startsWith('"')) {
            tokens.push_back({s, equals, TokenKind::Attribute});
            tokens.push_back({s + equals, 1, TokenKind::Punctuation});
            s += equals + 1;
            if (s >= e)
                return;
        }
        static const QRegularExpression number(QStringLiteral("^\\d+(\\.\\d+)?$"));
        const bool isNumber = number.match(QString::fromLatin1(line.sliced(s, e - s).toByteArray())).hasMatch();
        tokens.push_back({s, e - s, isNumber ? TokenKind::Number : TokenKind::String});
    };
    for (qsizetype i = start; i < end; ++i) {
        const char c = line[i];
        if (c == '"')
            quoted = !quoted;
        else if (!quoted && (c == ';' || c == ',')) {
            flush(i);
            tokens.push_back({i, 1, TokenKind::Punctuation});
            part = i + 1;
        }
    }
    flush(end);
}

class HttpHeadersHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype end = trimEnd(line, line.size());
        if (end == 0)
            return;
        const QString text = QString::fromUtf8(line.sliced(0, end).toByteArray());
        if (const QRegularExpressionMatch m = statusLine().match(text); m.hasMatch()) {
            tokens.push_back({0, qsizetype(m.capturedLength(1)), TokenKind::Tag, StyleBold});
            const qsizetype code = m.capturedStart(2);
            const bool error = m.captured(2).startsWith(QLatin1Char('4')) || m.captured(2).startsWith(QLatin1Char('5'));
            tokens.push_back({code, 3, error ? TokenKind::Invalid : TokenKind::Number, StyleBold});
            if (m.capturedLength(3) > 0)
                tokens.push_back({qsizetype(m.capturedStart(3)), qsizetype(m.capturedLength(3)), TokenKind::String, StyleBold});
            return;
        }
        if (const QRegularExpressionMatch m = requestLine().match(text); m.hasMatch() && line[0] != ' ') {
            tokens.push_back({0, qsizetype(m.capturedLength(1)), TokenKind::Tag, StyleBold});
            tokens.push_back({qsizetype(m.capturedStart(2)), qsizetype(m.capturedLength(2)), TokenKind::Link});
            if (m.capturedLength(3) > 0)
                tokens.push_back({qsizetype(m.capturedStart(3)), qsizetype(m.capturedLength(3)), TokenKind::Tag});
            return;
        }
        if (line[0] == ' ' || line[0] == '\t') { // an (obsolete) continuation line
            valueTokens(line, 0, end, tokens);
            return;
        }
        const qsizetype colon = headerColon(line);
        if (colon < 0)
            return; // e.g. a body after the blank line
        tokens.push_back({0, colon, TokenKind::Key});
        tokens.push_back({colon, 1, TokenKind::Punctuation});
        valueTokens(line, colon + 1, end, tokens);
    }
};

} // namespace

bool HttpHeadersFormat::isStartLine(QByteArrayView line)
{
    const QString text = QString::fromUtf8(line.sliced(0, trimEnd(line, line.size())).toByteArray());
    return statusLine().match(text).hasMatch() || (requestLine().match(text).hasMatch() && !text.startsWith(QLatin1Char(' ')));
}

int HttpHeadersFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == QLatin1String("headers"))
        return 100;
    // A status line and a header line.
    qsizetype firstEnd = head.indexOf('\n');
    if (firstEnd < 0)
        return 0;
    const QByteArrayView first = head.sliced(0, firstEnd);
    const QString text = QString::fromUtf8(first.sliced(0, trimEnd(first, first.size())).toByteArray());
    if (!statusLine().match(text).hasMatch() && !(requestLine().match(text).hasMatch() && text.contains(QLatin1String(" HTTP/"))))
        return 0;
    qsizetype secondEnd = head.indexOf('\n', firstEnd + 1);
    if (secondEnd < 0)
        secondEnd = head.size();
    return headerColon(head.sliced(firstEnd + 1, secondEnd - firstEnd - 1)) > 0 ? 90 : 50;
}

SyntaxHighlighter *HttpHeadersFormat::createHighlighter() const
{
    return new HttpHeadersHighlighter;
}

StructureTree HttpHeadersFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    int section = -1;
    bool inBody = false; // after the blank line that ends a header block
    for (qsizetype lineStart = 0; lineStart < text.size() && !cancelled;) {
        qsizetype lineEnd = text.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = text.size();
        const QByteArrayView line = text.sliced(lineStart, lineEnd - lineStart);
        const qsizetype end = trimEnd(line, line.size());
        const qint64 base = lineStart;
        lineStart = lineEnd + 1;
        if (end == 0) {
            inBody = section >= 0;
            continue;
        }
        if (isStartLine(line)) {
            StructureNode node;
            node.kind = StructureNode::Kind::Section;
            node.start = base;
            node.end = base + end;
            node.nameStart = base;
            node.nameLength = int(end);
            node.index = int(std::count_if(tree.nodes.begin(), tree.nodes.end(),
                                           [](const StructureNode &n) { return n.kind == StructureNode::Kind::Section; }));
            tree.nodes.push_back(node);
            section = int(tree.nodes.size()) - 1;
            inBody = false;
            continue;
        }
        if (inBody)
            continue; // a body is not checked
        if ((line[0] == ' ' || line[0] == '\t') && !tree.nodes.empty() && tree.nodes.back().kind == StructureNode::Kind::Scalar) {
            tree.nodes.back().end = base + end; // continuation line
            if (section >= 0)
                tree.nodes[size_t(section)].end = base + end;
            continue;
        }
        const qsizetype colon = headerColon(line);
        if (colon < 0) {
            if (tree.errors.size() < 1000)
                tree.errors.push_back({base, end, message(QT_TRANSLATE_NOOP("wplus::HttpHeadersFormat", "Expected Name: value"))});
            continue;
        }
        StructureNode node;
        node.kind = StructureNode::Kind::Scalar;
        node.start = base + std::min(skipBlanks(line, colon + 1), end);
        node.end = base + end;
        node.nameStart = base;
        node.nameLength = int(colon);
        node.parent = section;
        node.depth = section >= 0 ? 1 : 0;
        if (section >= 0) {
            StructureNode &parent = tree.nodes[size_t(section)];
            node.index = parent.childCount++;
            parent.end = base + end; // a message reaches to its last header
        }
        tree.nodes.push_back(node);
    }
    return tree;
}

void HttpHeadersFormat::formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const
{
    Q_UNUSED(tokens);
    const qsizetype end = trimEnd(line, line.size());
    if (end <= kBreakLongerThan)
        return;
    const qsizetype colon = headerColon(line);
    if (colon < 0)
        return;
    // Semicolons separate the parts of cookies and policies; without any, commas separate
    // list items (but "Wed, 21 Oct" in a date is no separator).
    const QByteArrayView value = line.sliced(colon + 1, end - colon - 1);
    char separator = ';';
    bool hasSemicolon = false;
    bool quoted = false;
    for (const char c : value) {
        if (c == '"')
            quoted = !quoted;
        else if (!quoted && c == ';')
            hasSemicolon = true;
    }
    if (!hasSemicolon)
        separator = ',';
    quoted = false;
    for (qsizetype i = colon + 1; i < end; ++i) {
        const char c = line[i];
        if (c == '"') {
            quoted = !quoted;
            continue;
        }
        if (quoted || c != separator)
            continue;
        const qsizetype next = skipBlanks(line, i + 1);
        if (next >= end)
            break;
        if (separator == ',' && i >= 3 && i + 2 < end) {
            // A weekday before the comma and a digit after it: a date.
            static const QByteArrayView days[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
            const QByteArrayView before = line.sliced(i - 3, 3);
            if (std::any_of(std::begin(days), std::end(days), [&](QByteArrayView d) { return d == before; }) && line[next] >= '0'
                && line[next] <= '9')
                continue;
        }
        breaks.push_back({next, 1});
    }
}

QString HttpHeadersFormat::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    const StructureNode &current = tree.nodes[size_t(node)];
    const auto name = [&](const StructureNode &n) { return QString::fromUtf8(read(n.nameStart, n.nameLength)); };
    if (current.kind == StructureNode::Kind::Section || current.parent < 0)
        return name(current);
    return name(tree.nodes[size_t(current.parent)]) + QStringLiteral(" › ") + name(current);
}

QString HttpHeadersPlugin::name() const
{
    return tr("HTTP Headers");
}

QString HttpHeadersPlugin::description() const
{
    return tr("Colors, structure and folding for HTTP headers; long values are broken at ; or , for display.");
}

void HttpHeadersPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    host.addFormat(&m_format);
}

void HttpHeadersPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
