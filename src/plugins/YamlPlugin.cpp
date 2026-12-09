#include "YamlPlugin.h"

#include "JsonPlugin.h"
#include "SimpleSettingsPage.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <map>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::YamlFormat", text);
}

bool isBlank(char c)
{
    return c == ' ' || c == '\t';
}

bool isKeyChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'
           || c == '.' || c == '$' || quint8(c) >= 0x80;
}

qsizetype skipBlanks(QByteArrayView line, qsizetype i)
{
    while (i < line.size() && isBlank(line[i]))
        ++i;
    return i;
}

qsizetype trimEnd(QByteArrayView line, qsizetype end)
{
    while (end > 0 && (isBlank(line[end - 1]) || line[end - 1] == '\r' || line[end - 1] == '\n'))
        --end;
    return end;
}

// "- " (or "-" at the end of the line) at i.
bool isItemAt(QByteArrayView line, qsizetype i, qsizetype end)
{
    return i < end && line[i] == '-' && (i + 1 >= end || isBlank(line[i + 1]));
}

// The end of a quoted scalar starting at `i` (after its closing quote), or -1 if it is not
// closed in [i, end).
qsizetype quotedEnd(QByteArrayView text, qsizetype i, qsizetype end)
{
    const char quote = text[i];
    for (qsizetype j = i + 1; j < end; ++j) {
        if (quote == '"' && text[j] == '\\') {
            ++j;
        } else if (text[j] == quote) {
            if (quote == '\'' && j + 1 < end && text[j + 1] == '\'') { // '' is a quote inside
                ++j;
                continue;
            }
            return j + 1;
        }
    }
    return -1;
}

// Where a comment starts in [from, end) (a # after a blank, outside quotes), or end.
qsizetype commentStart(QByteArrayView line, qsizetype from, qsizetype end)
{
    for (qsizetype i = from; i < end; ++i) {
        const char c = line[i];
        if ((c == '"' || c == '\'') && (i == from || isBlank(line[i - 1]) || QByteArrayView(":-[{,").contains(line[i - 1]))) {
            const qsizetype close = quotedEnd(line, i, end);
            if (close < 0)
                return end;
            i = close - 1;
        } else if (c == '#' && (i == 0 || isBlank(line[i - 1]))) {
            return i;
        }
    }
    return end;
}

// The end of the content of [from, end): without a comment and trailing blanks.
qsizetype valueEnd(QByteArrayView line, qsizetype from, qsizetype end)
{
    return std::max(from, trimEnd(line, commentStart(line, from, end)));
}

struct Key
{
    qsizetype start = 0;     // first byte of the key (a quote for quoted keys)
    qsizetype end = 0;       // after it
    qsizetype nameStart = 0; // the name without quotes
    qsizetype nameEnd = 0;
    qsizetype colon = 0;
};

// "key:" at i (followed by a blank or the end), plain or quoted.
std::optional<Key> keyAt(QByteArrayView line, qsizetype i, qsizetype end)
{
    if (i >= end)
        return std::nullopt;
    const char c = line[i];
    if (c == '"' || c == '\'') {
        const qsizetype close = quotedEnd(line, i, end);
        if (close < 0)
            return std::nullopt;
        const qsizetype colon = skipBlanks(line, close);
        if (colon < end && line[colon] == ':' && (colon + 1 >= end || isBlank(line[colon + 1])))
            return Key{i, close, i + 1, close - 1, colon};
        return std::nullopt;
    }
    if (QByteArrayView("[]{}&*!|>%@`#,").contains(c) || isItemAt(line, i, end))
        return std::nullopt;
    for (qsizetype j = i; j < end; ++j) {
        if (line[j] == '#' && j > i && isBlank(line[j - 1]))
            return std::nullopt;
        if (line[j] == ':' && (j + 1 >= end || isBlank(line[j + 1]))) {
            const qsizetype keyEnd = trimEnd(line, j);
            if (keyEnd <= i)
                return std::nullopt;
            return Key{i, keyEnd, i, keyEnd, j};
        }
    }
    return std::nullopt;
}

TokenKind scalarKind(QByteArrayView value)
{
    static const QRegularExpression number(QStringLiteral(
        "^[-+]?((\\d[\\d_]*)(\\.\\d*)?|\\.\\d+)([eE][-+]?\\d+)?$|^0x[0-9a-fA-F_]+$|^0o[0-7_]+$|^[-+]?\\.(inf|Inf|INF)$|^\\.(nan|NaN|NAN)$"));
    const QByteArray v = value.toByteArray();
    if (v == "null" || v == "Null" || v == "NULL" || v == "~")
        return TokenKind::Null;
    if (v == "true" || v == "True" || v == "TRUE" || v == "false" || v == "False" || v == "FALSE")
        return TokenKind::Boolean;
    if (number.match(QString::fromLatin1(v)).hasMatch())
        return TokenKind::Number;
    return TokenKind::String;
}

// A block scalar indicator at i: | or > with optional chomping/indentation (|-, >+, |2).
bool isBlockIndicator(QByteArrayView line, qsizetype i, qsizetype end)
{
    if (i >= end || (line[i] != '|' && line[i] != '>'))
        return false;
    qsizetype j = i + 1;
    while (j < end && (line[j] == '-' || line[j] == '+' || (line[j] >= '1' && line[j] <= '9')))
        ++j;
    j = skipBlanks(line, j);
    return j >= end || line[j] == '#';
}

// The tokens of a value (also inside flow collections) from i to end.
void valueTokens(QByteArrayView line, qsizetype i, qsizetype end, std::vector<Token> &tokens)
{
    int depth = 0;
    std::vector<char> flow; // '{' or '[' per level
    while (true) {
        i = skipBlanks(line, i);
        if (i >= end)
            return;
        const char c = line[i];
        if (c == '#' && (i == 0 || isBlank(line[i - 1]))) {
            tokens.push_back({i, end - i, TokenKind::Comment, 0});
            return;
        }
        const auto word = [&](qsizetype from) {
            qsizetype j = from;
            while (j < end && !isBlank(line[j]) && !(depth > 0 && QByteArrayView(",[]{}").contains(line[j])))
                ++j;
            return j;
        };
        if (c == '&' || c == '*') {
            const qsizetype j = word(i);
            tokens.push_back({i, j - i, TokenKind::Attribute, 0});
            i = j;
            continue;
        }
        if (c == '!') {
            const qsizetype j = word(i);
            tokens.push_back({i, j - i, TokenKind::Tag, 0});
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            const qsizetype close = quotedEnd(line, i, end);
            const qsizetype stop = close < 0 ? end : close;
            // A quoted key inside a flow mapping: {"a": 1}
            const qsizetype colon = skipBlanks(line, stop);
            const bool key = depth > 0 && flow.back() == '{' && colon < end && line[colon] == ':';
            tokens.push_back({i, stop - i, key ? TokenKind::Key : TokenKind::String, 0});
            i = stop;
            if (key) {
                tokens.push_back({colon, 1, TokenKind::Punctuation, 0});
                i = colon + 1;
            }
            continue;
        }
        if (c == '[' || c == '{') {
            tokens.push_back({i, 1, TokenKind::Bracket, 0});
            flow.push_back(c);
            ++depth;
            ++i;
            continue;
        }
        if ((c == ']' || c == '}') && depth > 0) {
            tokens.push_back({i, 1, TokenKind::Bracket, 0});
            flow.pop_back();
            --depth;
            ++i;
            continue;
        }
        if (c == ',' && depth > 0) {
            tokens.push_back({i, 1, TokenKind::Punctuation, 0});
            ++i;
            continue;
        }
        if (depth == 0 && isBlockIndicator(line, i, end)) {
            qsizetype j = i + 1;
            while (j < end && !isBlank(line[j]) && line[j] != '#')
                ++j;
            tokens.push_back({i, j - i, TokenKind::Punctuation, 0});
            i = j;
            continue;
        }
        // A plain scalar; in a flow mapping it may be a key.
        qsizetype j = i;
        if (depth > 0) {
            while (j < end && !QByteArrayView(",[]{}").contains(line[j])
                   && !(line[j] == ':' && (j + 1 >= end || isBlank(line[j + 1]) || QByteArrayView(",]}").contains(line[j + 1])))
                   && !(line[j] == '#' && isBlank(line[j - 1])))
                ++j;
        } else {
            j = commentStart(line, i, end);
        }
        const qsizetype stop = trimEnd(line, j);
        if (depth > 0 && j < end && line[j] == ':') {
            tokens.push_back({i, stop - i, TokenKind::Key, 0});
            tokens.push_back({j, 1, TokenKind::Punctuation, 0});
            i = j + 1;
            continue;
        }
        if (stop > i)
            tokens.push_back({i, stop - i, scalarKind(line.sliced(i, stop - i)), 0});
        i = std::max(j, i + 1);
    }
}

class YamlHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype end = trimEnd(line, line.size());
        qsizetype i = skipBlanks(line, 0);
        if (i >= end)
            return;
        if (i == 0 && (line.startsWith("---") || line.startsWith("...")) && (end == 3 || isBlank(line[3]))) {
            tokens.push_back({0, 3, TokenKind::Markup, 0});
            valueTokens(line, 3, end, tokens);
            return;
        }
        if (i == 0 && line[0] == '%') {
            tokens.push_back({0, end, TokenKind::Tag, 0});
            return;
        }
        if (line[i] == '#') {
            tokens.push_back({i, end - i, TokenKind::Comment, 0});
            return;
        }
        while (isItemAt(line, i, end) || (i < end && line[i] == '?' && (i + 1 >= end || isBlank(line[i + 1])))) {
            tokens.push_back({i, 1, TokenKind::Punctuation, 0});
            i = skipBlanks(line, i + 1);
        }
        if (const auto key = keyAt(line, i, end)) {
            tokens.push_back({key->start, key->end - key->start, TokenKind::Key, 0});
            tokens.push_back({key->colon, 1, TokenKind::Punctuation, 0});
            i = key->colon + 1;
        }
        valueTokens(line, i, end, tokens);
    }
};

// ---------------------------------------------------------------- the structure

class Parser
{
public:
    Parser(QByteArrayView text, const std::atomic_bool &cancelled, bool duplicateKeys = true)
        : m_text(text)
        , m_cancelled(cancelled)
        , m_duplicateKeys(duplicateKeys)
    {
    }

    StructureTree run()
    {
        for (qsizetype lineStart = 0; lineStart < m_text.size() && !m_cancelled;) {
            qsizetype lineEnd = m_text.indexOf('\n', lineStart);
            if (lineEnd < 0)
                lineEnd = m_text.size();
            if (lineStart >= m_skipUntil)
                line(lineStart, lineEnd);
            lineStart = lineEnd + 1;
        }
        finishBlock();
        closeAll();
        std::sort(m_tree.errors.begin(), m_tree.errors.end(),
                  [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        return std::move(m_tree);
    }

private:
    struct Level
    {
        int indent = 0;
        int node = -1;
        bool sequence = false;
        QSet<QByteArray> keys; // mappings: the keys so far (duplicates are errors)
    };

    void error(qint64 offset, qint64 length, const QString &text)
    {
        if (m_tree.errors.size() < YamlFormat::kMaxErrors)
            m_tree.errors.push_back({offset, length, text});
    }

    int addNode(StructureNode::Kind kind, qint64 start, qint64 end, int parent, qint64 nameStart = -1, int nameLength = 0)
    {
        StructureNode node;
        node.kind = kind;
        node.start = start;
        node.end = end;
        node.parent = parent;
        node.nameStart = nameStart;
        node.nameLength = nameLength;
        if (parent >= 0) {
            StructureNode &owner = m_tree.nodes[size_t(parent)];
            node.depth = owner.depth + 1;
            node.index = owner.childCount++;
        }
        m_tree.nodes.push_back(node);
        return int(m_tree.nodes.size()) - 1;
    }

    void extend(int node, qint64 end)
    {
        for (int i = node; i >= 0; i = m_tree.nodes[size_t(i)].parent)
            m_tree.nodes[size_t(i)].end = std::max(m_tree.nodes[size_t(i)].end, end);
    }

    void push(int indent, int node, bool sequence)
    {
        m_tree.nodes[size_t(node)].kind = sequence ? StructureNode::Kind::Array : StructureNode::Kind::Object;
        m_stack.push_back({indent, node, sequence, {}});
    }

    void closeAll()
    {
        m_stack.clear();
        m_pending = -1;
        m_lastScalar = -1;
    }

    void finishBlock()
    {
        if (m_block >= 0 && m_blockStart >= 0 && m_blockEnd > m_blockStart) {
            m_tree.ranges.push_back({m_blockStart, m_blockEnd, TokenKind::String, 0});
            m_tree.nodes[size_t(m_block)].kind = StructureNode::Kind::Section; // a block of text: it folds
        }
        m_block = -1;
    }

    void line(qsizetype lineStart, qsizetype lineEnd)
    {
        const QByteArrayView line = m_text.sliced(lineStart, lineEnd - lineStart);
        const qsizetype end = trimEnd(line, line.size());
        qsizetype indent = 0;
        while (indent < end && isBlank(line[indent]))
            ++indent;

        // The lines of a block scalar (| or >): everything indented deeper than its key.
        if (m_block >= 0) {
            if (indent >= end)
                return; // blank lines belong to it, but do not end it
            if (indent > m_blockIndent) {
                if (m_blockStart < 0)
                    m_blockStart = lineStart;
                m_blockEnd = lineStart + end;
                extend(m_block, m_blockEnd);
                return;
            }
            finishBlock();
        }
        if (indent >= end || line[indent] == '#')
            return; // blank or a comment

        if (lineStart == 0 || true) {
            if ((line.startsWith("---") || line.startsWith("...")) && (end == 3 || isBlank(line[3]))) {
                closeAll(); // the next document
                m_root = -1;
                return;
            }
            if (line[0] == '%')
                return; // a directive
        }
        for (qsizetype i = 0; i < indent; ++i) {
            if (line[i] == '\t') {
                error(lineStart + i, 1, message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "Tabs cannot be used for indentation in YAML")));
                break;
            }
        }
        const bool item = isItemAt(line, indent, end);

        // The value of the key (or item) before: a mapping or list indented deeper.
        if (m_pending >= 0) {
            if (indent > m_pendingIndent || (item && indent == m_pendingIndent && m_pendingIsKey))
                push(int(indent), m_pending, item);
            m_pending = -1;
        }
        // Lines indented less end the levels above; a list at the same indentation as its
        // key ends at the next key.
        while (!m_stack.empty()) {
            const Level &top = m_stack.back();
            if (top.indent > indent || (top.indent == indent && top.sequence && !item && m_stack.size() >= 2
                                        && m_stack[m_stack.size() - 2].indent == indent))
                m_stack.pop_back();
            else
                break;
        }
        if (m_stack.empty()) {
            if (m_root < 0) {
                m_root = addNode(StructureNode::Kind::Object, lineStart + indent, lineStart + end, -1);
                m_rootIndent = int(indent);
                if (!item && !keyAt(line, indent, end)) { // a document that is one value
                    m_tree.nodes[size_t(m_root)].kind = StructureNode::Kind::Scalar;
                    m_lastScalar = m_root;
                    return;
                }
                push(int(indent), m_root, item);
            } else if (m_tree.nodes[size_t(m_root)].kind == StructureNode::Kind::Scalar) {
                extend(m_root, lineStart + end); // a multi-line value
                return;
            } else {
                error(lineStart + indent, end - indent,
                      message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "The indentation does not match any level above")));
                push(int(indent), m_root, m_tree.nodes[size_t(m_root)].kind == StructureNode::Kind::Array);
            }
        }
        if (m_stack.back().indent < indent) {
            // Deeper than the entries here: the continuation of a plain value, or a mistake.
            if (m_lastScalar >= 0 && !item && !keyAt(line, indent, end)) {
                extend(m_lastScalar, lineStart + valueEnd(line, indent, end));
                return;
            }
            error(lineStart + indent, end - indent,
                  message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "The indentation does not match any level above")));
            return;
        }
        m_lastScalar = -1;
        entry(lineStart, line, indent, end);
    }

    // An entry of the level on top of the stack at `i`: "- item" or "key: value".
    void entry(qsizetype lineStart, QByteArrayView line, qsizetype i, qsizetype end)
    {
        Level &level = m_stack.back();
        const qsizetype stop = valueEnd(line, i, end);
        if (isItemAt(line, i, end)) {
            if (!level.sequence) {
                error(lineStart + i, 1,
                      message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "A list item cannot stand between the keys of a mapping")));
                return;
            }
            const int node = addNode(StructureNode::Kind::Scalar, lineStart + i, lineStart + stop, level.node);
            extend(node, lineStart + stop);
            const qsizetype j = skipBlanks(line, i + 1);
            if (j >= stop) {
                m_pending = node; // its value follows on the next lines
                m_pendingIndent = int(i);
                m_pendingIsKey = false;
                return;
            }
            if (isItemAt(line, j, end) || keyAt(line, j, end)) { // "- - x" or "- key: value"
                push(int(j), node, isItemAt(line, j, end));
                entry(lineStart, line, j, end);
                return;
            }
            value(node, lineStart, line, j, end, int(i), false);
            return;
        }
        if (level.sequence) {
            error(lineStart + i, stop - i,
                  message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "A key cannot stand between the items of a list")));
            return;
        }
        const auto key = keyAt(line, i, end);
        if (!key) {
            error(lineStart + i, stop - i, message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "Expected a key (key: value)")));
            return;
        }
        const QByteArray name = line.sliced(key->nameStart, key->nameEnd - key->nameStart).toByteArray();
        if (m_duplicateKeys && level.keys.contains(name))
            error(lineStart + key->nameStart, key->nameEnd - key->nameStart,
                  message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "The key \"%1\" is already used here")).arg(QString::fromUtf8(name)));
        level.keys.insert(name);
        const int node = addNode(StructureNode::Kind::Scalar, lineStart + i, lineStart + stop, level.node,
                                 lineStart + key->nameStart, int(key->nameEnd - key->nameStart));
        extend(node, lineStart + stop);
        value(node, lineStart, line, key->colon + 1, end, int(i), true);
    }

    // The value of `node` from j: empty (it follows on the next lines), a block scalar, a flow
    // collection, a quoted or a plain scalar.
    void value(int node, qsizetype lineStart, QByteArrayView line, qsizetype j, qsizetype end, int ownerIndent, bool isKey)
    {
        j = skipBlanks(line, j);
        while (j < end && (line[j] == '&' || line[j] == '!')) { // anchors and tags before the value
            while (j < end && !isBlank(line[j]))
                ++j;
            j = skipBlanks(line, j);
        }
        const qsizetype stop = valueEnd(line, j, end);
        if (j >= stop) {
            m_pending = node;
            m_pendingIndent = ownerIndent;
            m_pendingIsKey = isKey;
            return;
        }
        const char c = line[j];
        if (isBlockIndicator(line, j, end)) {
            m_block = node;
            m_blockIndent = ownerIndent;
            m_blockStart = -1;
            m_blockEnd = -1;
            return;
        }
        if (c == '[' || c == '{') {
            const qint64 close = flow(lineStart + j, node);
            extend(node, close);
            if (close > lineStart + qint64(line.size()))
                m_skipUntil = m_text.indexOf('\n', close) < 0 ? m_text.size() : m_text.indexOf('\n', close) + 1;
            return;
        }
        if (c == '"' || c == '\'') {
            if (quotedEnd(line, j, end) >= 0) {
                m_lastScalar = -1;
                return;
            }
            // Quoted values may continue on the next lines.
            const qsizetype close = quotedEnd(m_text, lineStart + j, m_text.size());
            const qsizetype next = m_text.indexOf('\n', lineStart);
            if (close < 0 || indentBefore(close) <= ownerIndent) {
                error(lineStart + end, 0, message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "The string is not closed")));
                return;
            }
            extend(node, close);
            if (next >= 0 && close > next)
                m_skipUntil = m_text.indexOf('\n', close) < 0 ? m_text.size() : m_text.indexOf('\n', close) + 1;
            return;
        }
        m_lastScalar = node; // plain values may continue on deeper lines
    }

    // The indentation of the line holding `offset`, if a line starts between `from` and it.
    int indentBefore(qint64 offset) const
    {
        const qsizetype lineStart = m_text.first(offset).lastIndexOf('\n') + 1;
        int indent = 0;
        while (lineStart + indent < m_text.size() && m_text[lineStart + indent] == ' ')
            ++indent;
        return indent;
    }

    // A flow collection at `open` ({ or [): its entries become children of `node`. Returns
    // the offset after its closing bracket.
    qint64 flow(qint64 open, int node)
    {
        const char closing = m_text[open] == '{' ? '}' : ']';
        const bool mapping = closing == '}';
        m_tree.nodes[size_t(node)].kind = mapping ? StructureNode::Kind::Object : StructureNode::Kind::Array;
        QSet<QByteArray> keys;
        qint64 i = open + 1;
        qint64 lastContent = open + 1;
        const auto skipSpace = [&] {
            while (i < m_text.size()) {
                const char c = m_text[i];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    ++i;
                } else if (c == '#' && isBlank(m_text[i - 1])) {
                    while (i < m_text.size() && m_text[i] != '\n')
                        ++i;
                } else {
                    break;
                }
            }
        };
        // A scalar in a flow collection: quoted, or plain up to , ] } or ": ".
        const auto scalarEnd = [&](qint64 from) -> qint64 {
            if (m_text[from] == '"' || m_text[from] == '\'') {
                const qsizetype close = quotedEnd(m_text, from, m_text.size());
                return close < 0 ? m_text.size() : close;
            }
            qint64 j = from;
            while (j < m_text.size() && !QByteArrayView(",[]{}\n").contains(m_text[j])
                   && !(m_text[j] == ':' && (j + 1 >= m_text.size() || isBlank(m_text[j + 1]) || m_text[j + 1] == '\n'
                                             || QByteArrayView(",]}").contains(m_text[j + 1]))))
                ++j;
            return trimEnd(m_text, j);
        };
        while (!m_cancelled) {
            skipSpace();
            if (i >= m_text.size()) {
                m_tree.nodes[size_t(node)].closed = false;
                error(lastContent, 0, message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "\"%1\" is missing")).arg(QLatin1Char(closing)));
                return lastContent;
            }
            const char c = m_text[i];
            if (c == closing)
                return i + 1;
            if (c == ',') {
                ++i;
                continue;
            }
            if (c == '}' || c == ']') {
                m_tree.nodes[size_t(node)].closed = false;
                error(i, 0, message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "\"%1\" is missing")).arg(QLatin1Char(closing)));
                return i;
            }
            const qint64 elementStart = i;
            qint64 nameStart = -1;
            int nameLength = 0;
            if (mapping && c != '[' && c != '{') {
                const qint64 keyEnd = scalarEnd(i);
                qint64 colon = keyEnd;
                while (colon < m_text.size() && isBlank(m_text[colon]))
                    ++colon;
                if (colon < m_text.size() && m_text[colon] == ':') {
                    const bool quoted = m_text[i] == '"' || m_text[i] == '\'';
                    nameStart = quoted ? i + 1 : i;
                    nameLength = int(quoted ? keyEnd - i - 2 : keyEnd - i);
                    const QByteArray name = m_text.sliced(nameStart, nameLength).toByteArray();
                    if (m_duplicateKeys && keys.contains(name))
                        error(nameStart, nameLength,
                              message(QT_TRANSLATE_NOOP("wplus::YamlFormat", "The key \"%1\" is already used here"))
                                  .arg(QString::fromUtf8(name)));
                    keys.insert(name);
                    i = colon + 1;
                    while (i < m_text.size() && isBlank(m_text[i]))
                        ++i;
                }
            }
            const int child = addNode(StructureNode::Kind::Scalar, elementStart, elementStart, node, nameStart, nameLength);
            qint64 stop = i;
            if (i < m_text.size() && (m_text[i] == '[' || m_text[i] == '{'))
                stop = flow(i, child);
            else if (i < m_text.size() && !QByteArrayView(",]}").contains(m_text[i]))
                stop = scalarEnd(i);
            m_tree.nodes[size_t(child)].end = std::max(stop, elementStart + 1);
            lastContent = stop;
            i = std::max(stop, i + (stop == i ? 0 : 0));
            if (i == elementStart) // nothing understood: step over it
                ++i;
        }
        return i;
    }

    QByteArrayView m_text;
    const std::atomic_bool &m_cancelled;
    bool m_duplicateKeys = true; // report a key used twice in one mapping
    StructureTree m_tree;
    std::vector<Level> m_stack;
    int m_root = -1;
    int m_rootIndent = 0;
    int m_pending = -1; // a key or item whose value follows on the next lines
    int m_pendingIndent = 0;
    bool m_pendingIsKey = false;
    int m_lastScalar = -1; // a plain value that deeper lines continue
    int m_block = -1;      // the key of a block scalar whose lines follow
    int m_blockIndent = 0;
    qint64 m_blockStart = -1;
    qint64 m_blockEnd = -1;
    qint64 m_skipUntil = 0; // lines of a multi-line flow collection or string are done
};

// ---------------------------------------------------------------- completion helpers

int columnOf(const std::function<QByteArray(qint64, qint64)> &read, qint64 offset)
{
    const qint64 from = std::max<qint64>(0, offset - 1024);
    const QByteArray before = read(from, offset - from);
    const qsizetype newline = before.lastIndexOf('\n');
    return int(before.size() - newline - 1);
}

// The last node that starts before `offset`.
int lastNodeBefore(const std::vector<StructureNode> &nodes, qint64 offset)
{
    const auto it = std::lower_bound(nodes.begin(), nodes.end(), offset,
                                     [](const StructureNode &node, qint64 value) { return node.start < value; });
    return int(it - nodes.begin()) - 1;
}

// The mapping (or list, `sequence`) above `lineStart` whose entries start in `column`.
int levelAt(const StructureTree &tree, const std::function<QByteArray(qint64, qint64)> &read, qint64 lineStart,
            int column, bool sequence)
{
    const auto &nodes = tree.nodes;
    int budget = 200;
    for (int i = lastNodeBefore(nodes, lineStart); i >= 0 && budget-- > 0; i = nodes[size_t(i)].parent) {
        const StructureNode &node = nodes[size_t(i)];
        const auto wanted = sequence ? StructureNode::Kind::Array : StructureNode::Kind::Object;
        if (node.kind != wanted || node.childCount == 0 || size_t(i) + 1 >= nodes.size())
            continue;
        const StructureNode &first = nodes[size_t(i) + 1];
        const qint64 at = !sequence && first.nameStart >= 0 ? first.nameStart : first.start;
        int col = columnOf(read, at);
        if (!sequence && at > 0 && (read(at - 1, 1) == "\"" || read(at - 1, 1) == "'"))
            --col; // a quoted key starts at its quote
        if (col == column)
            return i;
        if (col < column)
            return -1; // the caret is deeper than this level, but not at a level of its own
    }
    return -1;
}

template<typename F>
void forEachChild(const std::vector<StructureNode> &nodes, int parent, int &budget, F f)
{
    for (size_t i = size_t(parent) + 1; i < nodes.size() && budget > 0; ++i, --budget) {
        if (nodes[i].depth <= nodes[size_t(parent)].depth)
            break;
        if (nodes[i].parent == parent)
            f(int(i));
    }
}

// The value text of a scalar entry ("id: 1" -> "1"; "- 1" -> "1"), without a comment.
QByteArray scalarValue(const StructureNode &node, const std::function<QByteArray(qint64, qint64)> &read)
{
    if (node.kind != StructureNode::Kind::Scalar)
        return {};
    QByteArray text = read(node.start, node.end - node.start);
    if (node.nameStart >= 0) {
        const qsizetype colon = text.indexOf(':', node.nameStart + node.nameLength - node.start);
        text = colon < 0 ? QByteArray() : text.mid(colon + 1);
    } else if (text.startsWith('-')) {
        text = text.mid(1);
    }
    text = text.trimmed();
    return text.left(valueEnd(text, 0, text.size()));
}

// Predicts the next value from those of the entries before (via the JSON rules).
QByteArray predict(const QList<QByteArray> &values)
{
    bool plain = true;
    QList<QByteArray> json;
    for (const QByteArray &value : values) {
        if (value.startsWith('"') || value.startsWith('\'')) {
            plain = false;
            json << '"' + value.mid(1, value.size() - 2) + '"';
        } else if (value.isEmpty() || scalarKind(value) == TokenKind::String) {
            json << '"' + value + '"';
        } else {
            json << value;
        }
    }
    QByteArray next = JsonFormat::predictNext(json);
    if (plain && next.size() >= 2 && next.startsWith('"') && next.endsWith('"')) {
        const QByteArray inner = next.mid(1, next.size() - 2);
        if (scalarKind(inner) == TokenKind::String && !inner.contains(": ") && !inner.startsWith(' '))
            next = inner;
    }
    return next;
}

struct LineStart
{
    qsizetype indent = 0;  // blanks before the first item marker or key
    qsizetype content = 0; // after "- " markers: where a key starts
    qsizetype dash = -1;   // the last "- " marker, or -1
};

LineStart lineStartOf(QByteArrayView before)
{
    LineStart result;
    result.indent = skipBlanks(before, 0);
    qsizetype i = result.indent;
    while (i < before.size() && before[i] == '-' && i + 1 < before.size() && before[i + 1] == ' ') {
        result.dash = i;
        i = skipBlanks(before, i + 1);
    }
    result.content = i;
    return result;
}

// The keys of the entries (mappings) of `list`, in the order they first appear, with how
// many entries have each and their values.
struct KeyInfo
{
    QByteArray name;
    int entries = 0;
    QList<QByteArray> values;
};

std::vector<KeyInfo> entryKeys(const std::vector<StructureNode> &nodes, int list, int skip, qint64 before,
                               const std::function<QByteArray(qint64, qint64)> &read, int *entries)
{
    std::vector<KeyInfo> keys;
    int budget = YamlFormat::kMaxScannedNodes;
    *entries = 0;
    forEachChild(nodes, list, budget, [&](int child) {
        const StructureNode &item = nodes[size_t(child)];
        if (child == skip || item.kind != StructureNode::Kind::Object || item.start >= before)
            return;
        ++*entries;
        forEachChild(nodes, child, budget, [&](int member) {
            const StructureNode &node = nodes[size_t(member)];
            if (node.nameStart < 0)
                return;
            const QByteArray name = read(node.nameStart, node.nameLength);
            auto it = std::find_if(keys.begin(), keys.end(), [&](const KeyInfo &k) { return k.name == name; });
            if (it == keys.end())
                it = keys.insert(keys.end(), KeyInfo{name, 0, {}});
            ++it->entries;
            if (node.kind == StructureNode::Kind::Scalar)
                it->values << scalarValue(node, read);
        });
    });
    return keys;
}

} // namespace

int YamlFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == QLatin1String("yaml") || suffix == QLatin1String("yml"))
        return 100;
    if (head.startsWith("%YAML"))
        return 90;
    if (head.startsWith("---\n") || head.startsWith("---\r\n"))
        return 40;
    return 0;
}

SyntaxHighlighter *YamlFormat::createHighlighter() const
{
    return new YamlHighlighter;
}

StructureTree YamlFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    return Parser(text, cancelled, m_warnDuplicateKeys).run();
}

std::optional<TypingAction> YamlFormat::newline(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArray lineEnding = context.lineEnding.toByteArray();
    const QByteArray unit = context.indentUnit.contains('\t') || context.indentUnit.isEmpty()
                                ? defaultIndentUnit()
                                : context.indentUnit.toByteArray(); // YAML indents with spaces
    const LineStart start = lineStartOf(before);
    const QByteArray indent(start.indent, ' ');
    qsizetype restEnd = context.after.indexOf('\n');
    QByteArrayView rest = restEnd < 0 ? context.after : context.after.first(restEnd);
    rest = rest.first(trimEnd(rest, rest.size()));
    if (context.softBreak)
        return TypingAction{lineEnding + QByteArray(start.content, ' '), -1, 0, 0};

    const qsizetype contentEnd = valueEnd(before, start.content, before.size());
    // An empty item: Enter ends the list and removes the "- ".
    if (start.dash >= 0 && contentEnd <= start.content && rest.isEmpty())
        return TypingAction{QByteArray(), -1, 0, before.size() - start.dash};
    if (!rest.isEmpty())
        return TypingAction{lineEnding + QByteArray(start.content, ' '), -1, 0, 0};
    const QByteArrayView content = before.sliced(start.content, contentEnd - start.content);
    // "key:" (a mapping or list follows) and "key: |" (a block of text follows): one level deeper.
    if (content.endsWith(':') || (content.size() >= 1 && isBlockIndicator(content, content.lastIndexOf(' ') + 1, content.size())
                                  && (content.lastIndexOf(' ') < 0 || content[content.lastIndexOf(' ') - 1] == ':')))
        return TypingAction{lineEnding + QByteArray(start.content, ' ') + unit, -1, 0, 0};
    if (content.endsWith('-') && start.dash < 0 && content.size() == 1) // a lone "-"
        return TypingAction{lineEnding + QByteArray(start.content, ' ') + unit, -1, 0, 0};
    // A list of values goes on with a new item; an entry "- key: value" with its next key.
    if (start.dash >= 0) {
        if (keyAt(before, start.content, contentEnd))
            return TypingAction{lineEnding + QByteArray(start.content, ' '), -1, 0, 0};
        return TypingAction{lineEnding + QByteArray(start.dash, ' ') + "- ", -1, 0, 0};
    }
    return TypingAction{lineEnding + indent, -1, 0, 0};
}

std::optional<TypingAction> YamlFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    const bool openSpace = next == 0 || next == '\n' || next == '\r' || next == ' ' || next == ',' || next == ']' || next == '}';
    // Inside a comment nothing happens.
    if (commentStart(before, 0, before.size()) < before.size())
        return std::nullopt;
    if ((character == U']' && next == ']') || (character == U'}' && next == '}'))
        return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
    // A space after the "key: " that is there already is not doubled.
    if (character == U' ' && before.endsWith(": ") && next != ' ')
        return TypingAction{QByteArray(), -1, 0, 0};
    if ((character == U'"' || character == U'\'') && next == char(character)) {
        // Typing the closing quote that is there already.
        int quotes = 0;
        for (const char c : before)
            quotes += c == char(character) ? 1 : 0;
        if (quotes % 2 == 1)
            return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
    }
    if (!openSpace)
        return std::nullopt;
    const char previous = before.isEmpty() ? ' ' : before.back();
    if (character == U'[')
        return TypingAction{"[]", 1, 0, 0};
    if (character == U'{')
        return TypingAction{"{}", 1, 0, 0};
    if ((character == U'"' || character == U'\'') && (isBlank(previous) || QByteArrayView(":[{,-").contains(previous)))
        return TypingAction{QByteArray(2, char(character)), 1, 0, 0};
    // "name" + ':' at the end of a key line: "name: ".
    if (character == U':' && (next == 0 || next == '\n' || next == '\r')) {
        const LineStart start = lineStartOf(before);
        const QByteArrayView word = before.sliced(start.content);
        if (!word.isEmpty() && std::all_of(word.begin(), word.end(), isKeyChar))
            return TypingAction{": ", -1, 0, 0};
    }
    return std::nullopt;
}

std::optional<TypingAction> YamlFormat::backspace(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    if (before.isEmpty() || after.isEmpty())
        return std::nullopt;
    const char open = before.back();
    const char close = after.front();
    if ((open == '[' && close == ']') || (open == '{' && close == '}') || (open == '"' && close == '"')
        || (open == '\'' && close == '\''))
        return TypingAction{QByteArray(), -1, 1, 1};
    return std::nullopt;
}

CompletionResult YamlFormat::completeWith(const CompletionRequest &request, const CompletionHints *hints) const
{
    CompletionResult result;
    if (!request.tree)
        return result;
    const auto &nodes = request.tree->nodes;
    const auto read = request.read;
    const QByteArrayView before = request.before;
    const LineStart start = lineStartOf(before);
    const QByteArrayView prefix = before.sliced(start.content);
    if (hints) { // a value after "key: ": what the schema allows for it
        static const QRegularExpression keyValue(QStringLiteral("^([\"']?)([^#:\"']+)\\1\\s*:\\s+(\\S*)$"));
        const QRegularExpressionMatch m = keyValue.match(QString::fromUtf8(prefix));
        if (m.hasMatch()) {
            const qint64 keyOffset = request.offset - before.size() + start.content + m.capturedLength(1);
            int mapping = -2;
            for (size_t i = 0; i < nodes.size() && mapping == -2; ++i) {
                if (nodes[i].nameStart == keyOffset)
                    mapping = nodes[i].parent;
            }
            if (mapping >= 0) {
                const QString typed = m.captured(3).toLower();
                for (const CompletionHint &hint : (*hints)(mapping, m.captured(2).trimmed())) {
                    if (!typed.isEmpty() && !hint.text.toLower().contains(typed))
                        continue;
                    CompletionItem item;
                    item.label = hint.text;
                    item.detail = hint.detail;
                    item.text = hint.kind == CompletionHint::Kind::String ? YamlDataConverter::scalarText(hint.text)
                                : hint.kind == CompletionHint::Kind::Null ? QByteArray("null")
                                                                          : hint.text.toUtf8();
                    result.items.push_back(item);
                }
                result.replaceBefore = m.capturedLength(3);
            }
            return result;
        }
    }
    if (!std::all_of(prefix.begin(), prefix.end(), isKeyChar))
        return result; // not at a key
    const bool asked = request.typed == 0;
    if (!asked && (prefix.isEmpty() || !isKeyChar(char(request.typed < 128 ? request.typed : 'a'))))
        return result;
    const qint64 lineStart = request.offset - before.size();

    // The mapping the key goes into: a new entry of a list, or a mapping above at this column.
    int list = -1;
    int mapping = -1;
    if (start.dash >= 0) {
        list = levelAt(*request.tree, read, lineStart, int(start.dash), true);
    } else {
        mapping = levelAt(*request.tree, read, lineStart, int(start.content), false);
        if (mapping >= 0 && nodes[size_t(mapping)].parent >= 0
            && nodes[size_t(nodes[size_t(mapping)].parent)].kind == StructureNode::Kind::Array)
            list = nodes[size_t(mapping)].parent;
    }
    if (list < 0 && mapping < 0)
        return result;

    QSet<QByteArray> present;
    int budget = kMaxScannedNodes;
    if (mapping >= 0) {
        forEachChild(nodes, mapping, budget, [&](int member) {
            const StructureNode &node = nodes[size_t(member)];
            if (node.nameStart >= 0 && node.start < lineStart)
                present.insert(read(node.nameStart, node.nameLength));
        });
    }
    struct Stats
    {
        int siblings = 0;
        int order = 0;
        int elsewhere = 0;
    };
    std::map<QByteArray, Stats> keys;
    // The schema's keys: of the mapping, or of a new item of the list.
    const std::vector<CompletionHint> keyHints =
        hints ? (*hints)(mapping >= 0 ? mapping : list, QString()) : std::vector<CompletionHint>();
    std::map<QByteArray, const CompletionHint *> hinted;
    for (const CompletionHint &hint : keyHints) {
        hinted[hint.text.toUtf8()] = &hint;
        keys[hint.text.toUtf8()];
    }
    int entries = 0;
    if (list >= 0) {
        const auto siblings = entryKeys(nodes, list, mapping, lineStart, read, &entries);
        for (size_t i = 0; i < siblings.size(); ++i)
            keys[siblings[i].name] = Stats{siblings[i].entries, int(i), 0};
    }
    budget = kMaxScannedNodes;
    for (size_t i = 0; i < nodes.size() && budget > 0; ++i, --budget) {
        const StructureNode &node = nodes[i];
        if (node.nameStart >= 0 && node.parent != mapping && !(node.start >= lineStart && node.start <= request.offset))
            ++keys[read(node.nameStart, node.nameLength)].elsewhere;
    }

    struct Candidate
    {
        QByteArray key;
        Stats stats;
        bool startsWith;
        const CompletionHint *hint;
    };
    std::vector<Candidate> candidates;
    const QByteArray lowered = prefix.toByteArray().toLower();
    for (const auto &[key, stats] : keys) {
        const QByteArray lowerKey = key.toLower();
        if (present.contains(key) || key.isEmpty() || key == prefix || (!lowered.isEmpty() && !lowerKey.contains(lowered)))
            continue;
        const auto hint = hinted.find(key);
        candidates.push_back({key, stats, lowerKey.startsWith(lowered), hint == hinted.end() ? nullptr : hint->second});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        if (a.startsWith != b.startsWith)
            return a.startsWith;
        if ((a.hint != nullptr) != (b.hint != nullptr)) // the schema's keys first, required ones at the top
            return a.hint != nullptr;
        if (a.hint && a.hint->preferred != b.hint->preferred)
            return a.hint->preferred;
        if (a.stats.siblings != b.stats.siblings)
            return a.stats.siblings > b.stats.siblings;
        if (a.stats.siblings > 0 && a.stats.order != b.stats.order)
            return a.stats.order < b.stats.order;
        if (a.stats.elsewhere != b.stats.elsewhere)
            return a.stats.elsewhere > b.stats.elsewhere;
        return a.key < b.key;
    });
    if (candidates.size() > 50)
        candidates.resize(50);
    const bool hasColon = request.after.startsWith(':');
    result.replaceBefore = prefix.size();
    for (const Candidate &candidate : candidates) {
        CompletionItem item;
        item.label = QString::fromUtf8(candidate.key);
        item.detail = candidate.hint ? candidate.hint->detail
                      : candidate.stats.siblings > 0
                          ? QCoreApplication::translate("wplus::YamlFormat", "in %1 of %2 entries")
                                .arg(candidate.stats.siblings)
                                .arg(entries)
                          : QCoreApplication::translate("wplus::YamlFormat", "in this file");
        item.text = candidate.key + (hasColon ? "" : ": ");
        result.items.push_back(item);
    }
    return result;
}


namespace {

// The hint for a partly typed name: required ones first, then in the schema's order.
const CompletionHint *bestHint(const std::vector<CompletionHint> &hints, const QString &typed, const QSet<QString> &present)
{
    const CompletionHint *best = nullptr;
    for (const CompletionHint &hint : hints) {
        if (present.contains(hint.text) || !hint.text.startsWith(typed) || hint.text.size() <= typed.size())
            continue;
        if (!best || (hint.preferred && !best->preferred))
            best = &hint;
    }
    return best;
}

// The first required one that is not there yet.
const CompletionHint *firstRequired(const std::vector<CompletionHint> &hints, const QSet<QString> &present)
{
    for (const CompletionHint &hint : hints)
        if (hint.preferred && !present.contains(hint.text))
            return &hint;
    return nullptr;
}

} // namespace

std::optional<InlineSuggestion> YamlFormat::suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const
{
    if (!request.tree || request.tree->nodes.empty())
        return std::nullopt;
    const auto &nodes = request.tree->nodes;
    // A new line after the last key ends no block yet: then the top mapping (the indentation decides below).
    int container = request.container;
    if (container < 0 && nodes.front().kind == StructureNode::Kind::Object)
        container = 0;
    if (container < 0 || nodes[size_t(container)].kind != StructureNode::Kind::Object)
        return std::nullopt;
    // A key at the start of the line: only blanks and a partly typed key, no ':' yet, nothing after.
    const QByteArrayView before = request.before;
    const QByteArrayView typedBytes = before.trimmed();
    for (const char c : typedBytes)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '$'))
            return std::nullopt;
    qsizetype lineEnd = request.after.indexOf('\n');
    if (lineEnd < 0)
        lineEnd = request.after.size();
    if (!request.after.first(lineEnd).trimmed().isEmpty())
        return std::nullopt;
    // The mapping's own keys sit at this indentation: the first member's column.
    QSet<QString> present;
    int budget = kMaxScannedNodes;
    qint64 column = -1;
    forEachChild(nodes, container, budget, [&](int member) {
        const StructureNode &node = nodes[size_t(member)];
        if (node.nameStart < 0)
            return;
        present.insert(QString::fromUtf8(request.read(node.nameStart, node.nameLength)));
        if (column < 0) {
            const qint64 from = std::max<qint64>(0, node.nameStart - 512);
            const QByteArray head = request.read(from, node.nameStart - from);
            column = node.nameStart - (from + head.lastIndexOf('\n') + 1);
        }
    });
    qsizetype blanks = 0;
    while (blanks < before.size() && (before[blanks] == ' ' || before[blanks] == '\t'))
        ++blanks;
    if (column >= 0 && blanks != column)
        return std::nullopt; // not a key of this mapping
    const std::vector<CompletionHint> keys = hints(container, QString());
    const QString typed = QString::fromUtf8(typedBytes);
    if (typed.isEmpty()) {
        if (const CompletionHint *hint = firstRequired(keys, present))
            return InlineSuggestion{hint->text.toUtf8() + ": ", 0};
        return std::nullopt;
    }
    if (const CompletionHint *hint = bestHint(keys, typed, present))
        return InlineSuggestion{hint->text.mid(typed.size()).toUtf8() + ": ", 0};
    return std::nullopt;
}

std::optional<InlineSuggestion> YamlFormat::suggestInline(const CompletionRequest &request) const
{
    if (!request.tree)
        return std::nullopt;
    qsizetype restEnd = request.after.indexOf('\n');
    const QByteArrayView rest = restEnd < 0 ? request.after : request.after.first(restEnd);
    if (trimEnd(rest, rest.size()) > 0)
        return std::nullopt; // only at the end of a line
    const auto &nodes = request.tree->nodes;
    const auto read = request.read;
    const QByteArrayView before = request.before;
    const LineStart start = lineStartOf(before);
    const qint64 lineStart = request.offset - before.size();

    int list = -1;
    int mapping = -1;
    if (start.dash >= 0) {
        list = levelAt(*request.tree, read, lineStart, int(start.dash), true);
    } else if (start.content > 0) {
        mapping = levelAt(*request.tree, read, lineStart, int(start.content), false);
        if (mapping >= 0 && nodes[size_t(mapping)].parent >= 0
            && nodes[size_t(nodes[size_t(mapping)].parent)].kind == StructureNode::Kind::Array)
            list = nodes[size_t(mapping)].parent;
    }
    if (list < 0)
        return std::nullopt;
    int entries = 0;
    const std::vector<KeyInfo> keys = entryKeys(nodes, list, mapping, lineStart, read, &entries);
    if (entries == 0 || keys.empty())
        return std::nullopt;
    const auto valueFor = [&](const KeyInfo &key) {
        return predict(key.values.mid(std::max<qsizetype>(0, key.values.size() - 50)));
    };

    const QByteArrayView content = before.sliced(start.content);
    // The value of a key being typed: "id: |" or "name: An|".
    if (const auto key = keyAt(content, 0, content.size()); key && content.size() > key->colon) {
        const QByteArray name = content.sliced(key->nameStart, key->nameEnd - key->nameStart).toByteArray();
        QByteArrayView typed = content.sliced(key->colon + 1);
        while (!typed.isEmpty() && isBlank(typed.front()))
            typed = typed.sliced(1);
        if (!content.sliced(key->colon + 1).startsWith(' '))
            return std::nullopt;
        for (const KeyInfo &info : keys) {
            if (info.name != name)
                continue;
            const QByteArray next = valueFor(info);
            if (!next.isEmpty() && next.startsWith(typed) && next.size() > typed.size())
                return InlineSuggestion{next.mid(typed.size()), 0};
        }
        return std::nullopt;
    }
    if (!content.isEmpty())
        return std::nullopt;
    // A new line in an entry: its next key. After "- ": the first key of a new entry.
    QSet<QByteArray> present;
    if (mapping >= 0) {
        int budget = kMaxScannedNodes;
        forEachChild(nodes, mapping, budget, [&](int member) {
            if (nodes[size_t(member)].nameStart >= 0 && nodes[size_t(member)].start < lineStart)
                present.insert(read(nodes[size_t(member)].nameStart, nodes[size_t(member)].nameLength));
        });
    }
    for (const KeyInfo &key : keys) {
        if (present.contains(key.name) || key.entries * 2 < entries)
            continue; // only keys most entries have
        return InlineSuggestion{key.name + ": " + valueFor(key), 0};
    }
    return std::nullopt;
}

QString YamlFormat::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_$][A-Za-z0-9_$-]*$"));
    QStringList parts;
    for (int i = node; i >= 0; i = tree.nodes[size_t(i)].parent) {
        const StructureNode &current = tree.nodes[size_t(i)];
        if (current.parent < 0)
            break;
        const StructureNode &parent = tree.nodes[size_t(current.parent)];
        if (parent.kind == StructureNode::Kind::Array || current.nameStart < 0) {
            parts.prepend(QStringLiteral("[%1]").arg(current.index));
        } else {
            const QString key = QString::fromUtf8(read(current.nameStart, current.nameLength));
            parts.prepend(identifier.match(key).hasMatch() ? QLatin1Char('.') + key : QStringLiteral("['%1']").arg(key));
        }
    }
    return QLatin1Char('$') + parts.join(QString());
}

QString YamlPlugin::name() const
{
    return tr("YAML");
}

QString YamlPlugin::description() const
{
    return tr("Highlighting, error markers, structure and completion for YAML files.");
}

void YamlPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    YamlFormat::Options options;
    options.indentWidth = host.value(QStringLiteral("indentWidth"), options.indentWidth).toInt();
    options.warnDuplicateKeys = host.value(QStringLiteral("warnDuplicateKeys"), options.warnDuplicateKeys).toBool();
    m_format.setOptions(options);
    host.addFormat(&m_format);
}

void YamlPlugin::setOptions(const YamlFormat::Options &options)
{
    if (options == m_format.options())
        return;
    m_format.setOptions(options);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("indentWidth"), m_format.options().indentWidth);
    m_host->setValue(QStringLiteral("warnDuplicateKeys"), options.warnDuplicateKeys);
    m_host->removeFormat(&m_format); // open documents are analyzed again
    m_host->addFormat(&m_format);
}

// Preferences > Plugins > YAML.
PluginSettingsPage *YamlPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    const YamlFormat::Options options = m_format.options();
    auto *width = new QSpinBox(page);
    width->setObjectName(QStringLiteral("yamlIndentWidth"));
    width->setRange(1, 8);
    width->setSuffix(tr(" spaces"));
    width->setValue(options.indentWidth);
    auto *duplicates = new QCheckBox(tr("Report a key used twice in one mapping"), page);
    duplicates->setObjectName(QStringLiteral("yamlWarnDuplicateKeys"));
    duplicates->setChecked(options.warnDuplicateKeys);
    auto *form = new QFormLayout;
    form->addRow(tr("Indentation per level:"), width);
    auto *note = new QLabel(tr("YAML indents with spaces only. The width applies where the document does not show its "
                               "own yet; an .editorconfig file or the status bar field still decide."),
                            page);
    note->setWordWrap(true);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(duplicates);
    layout->addWidget(note);
    layout->addStretch();
    page->onApply([this, width, duplicates] { setOptions({width->value(), duplicates->isChecked()}); });
    return page;
}

void YamlPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
