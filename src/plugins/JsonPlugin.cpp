#include "JsonPlugin.h"
#include "SimpleSettingsPage.h"

#include <wplus/DuplicateNames.h>

#include <QCheckBox>
#include <QLabel>
#include <QVBoxLayout>

#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QMap>
#include <QSet>

#include <map>

#include <algorithm>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::JsonFormat", text);
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isWordStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

bool isWordChar(char c)
{
    return isWordStart(c) || isDigit(c);
}

bool isNumberChar(char c)
{
    return isDigit(c) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
}

// -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
bool isValidNumber(QByteArrayView n)
{
    qsizetype i = 0;
    const qsizetype size = n.size();
    auto digits = [&] {
        const qsizetype from = i;
        while (i < size && isDigit(n[i]))
            ++i;
        return i > from;
    };
    if (i < size && n[i] == '-')
        ++i;
    if (i < size && n[i] == '0')
        ++i;
    else if (!digits())
        return false;
    if (i < size && n[i] == '.') {
        ++i;
        if (!digits())
            return false;
    }
    if (i < size && (n[i] == 'e' || n[i] == 'E')) {
        ++i;
        if (i < size && (n[i] == '+' || n[i] == '-'))
            ++i;
        if (!digits())
            return false;
    }
    return i == size;
}

// Scans a string starting at the quote `from`. Returns its end; `terminated`
// is false if the line or the text ends first (JSON strings are single-line).
template<typename Text>
qint64 scanString(const Text &text, qint64 from, qint64 size, char quote, bool &terminated)
{
    qint64 i = from + 1;
    while (i < size) {
        const char c = text[i];
        if (c == '\\') {
            i += 2;
            continue;
        }
        if (c == quote) {
            terminated = true;
            return i + 1;
        }
        if (c == '\n' || c == '\r')
            break;
        ++i;
    }
    terminated = false;
    return std::min(i, size);
}

class JsonHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype n = line.size();
        qsizetype i = 0;
        while (i < n) {
            const char c = line[i];
            const qsizetype start = i;
            if (c == ' ' || c == '\t') {
                ++i;
            } else if (c == '"' || c == '\'') {
                bool terminated = false;
                i = scanString(line, i, n, c, terminated);
                qsizetype j = i;
                while (j < n && (line[j] == ' ' || line[j] == '\t'))
                    ++j;
                const bool key = j < n && line[j] == ':';
                tokens.push_back({start, i - start, c == '\'' ? TokenKind::Invalid : key ? TokenKind::Key : TokenKind::String});
            } else if (c == '{' || c == '}' || c == '[' || c == ']') {
                tokens.push_back({start, 1, TokenKind::Bracket});
                ++i;
            } else if (c == ',' || c == ':') {
                tokens.push_back({start, 1, TokenKind::Punctuation});
                ++i;
            } else if (c == '-' || isDigit(c)) {
                while (i < n && isNumberChar(line[i]))
                    ++i;
                tokens.push_back({start, i - start, TokenKind::Number});
            } else if (c == '/' && i + 1 < n && line[i + 1] == '/') {
                tokens.push_back({start, n - start, TokenKind::Comment});
                i = n;
            } else if (c == '/' && i + 1 < n && line[i + 1] == '*') {
                const qsizetype close = QByteArrayView(line).indexOf("*/", i + 2);
                i = close < 0 ? n : close + 2;
                tokens.push_back({start, i - start, TokenKind::Comment});
            } else if (isWordStart(c)) {
                while (i < n && isWordChar(line[i]))
                    ++i;
                const QByteArrayView word = line.sliced(start, i - start);
                qsizetype j = i;
                while (j < n && (line[j] == ' ' || line[j] == '\t'))
                    ++j;
                const TokenKind kind = word == "true" || word == "false" ? TokenKind::Boolean
                                       : word == "null"                  ? TokenKind::Null
                                       : j < n && line[j] == ':'         ? TokenKind::Key // unquoted key (an error)
                                                                         : TokenKind::Invalid;
                tokens.push_back({start, i - start, kind});
            } else {
                // Bytes >= 0x80 (e.g. text outside a string) and other characters.
                while (i < n && line[i] != ' ' && line[i] != '\t' && !QByteArrayView("{}[],:\"").contains(line[i]))
                    ++i;
                tokens.push_back({start, i - start, TokenKind::Invalid});
            }
        }
    }
};

// A tolerant, iterative JSON parser (deep nesting cannot overflow the stack).
class Parser
{
public:
    Parser(QByteArrayView text, const std::atomic_bool &cancelled, StructureTree &tree, const JsonFormat::Options &options)
        : m_text(text)
        , m_size(text.size())
        , m_cancelled(cancelled)
        , m_tree(tree)
        , m_options(options)
    {
    }

    void run()
    {
        skipSpace();
        if (m_i >= m_size)
            return; // an empty document is fine
        parseValue();
        while (!m_stack.empty() && !m_cancelled)
            step();
        if (m_cancelled)
            return;
        skipSpace();
        if (m_i < m_size) {
            qint64 lineEnd = m_i;
            while (lineEnd < m_size && m_text[lineEnd] != '\n' && m_text[lineEnd] != '\r')
                ++lineEnd;
            error(m_i, lineEnd - m_i, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unexpected text after the end of the JSON value")));
        }
        std::stable_sort(m_tree.errors.begin(), m_tree.errors.end(),
                         [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
    }

private:
    enum class State { Start, Key, Colon, Value, After };
    struct Frame
    {
        int node;
        bool object;
        State state;
        qint64 keyStart = -1;
        int keyLength = 0;
    };

    char at(qint64 i) const { return m_text[i]; }

    void error(qint64 offset, qint64 length, const QString &text)
    {
        if (m_tree.errors.size() < JsonFormat::kMaxErrors)
            m_tree.errors.push_back({offset, length, text});
    }

    void skipSpace()
    {
        while (m_i < m_size) {
            const char c = at(m_i);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_i;
            } else if (c == '/' && m_i + 1 < m_size && (at(m_i + 1) == '/' || at(m_i + 1) == '*')) {
                const qint64 start = m_i;
                if (at(m_i + 1) == '/') {
                    while (m_i < m_size && at(m_i) != '\n' && at(m_i) != '\r')
                        ++m_i;
                } else {
                    const qsizetype close = m_text.indexOf("*/", m_i + 2);
                    m_i = close < 0 ? m_size : close + 2;
                }
                if (!m_options.allowComments)
                    error(start, m_i - start, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Comments are not allowed in JSON")));
            } else {
                break;
            }
        }
    }

    int addNode(StructureNode::Kind kind, qint64 start)
    {
        StructureNode node;
        node.kind = kind;
        node.start = start;
        node.end = start;
        if (!m_stack.empty()) {
            const Frame &frame = m_stack.back();
            StructureNode &parent = m_tree.nodes[size_t(frame.node)];
            node.parent = frame.node;
            node.depth = parent.depth + 1;
            node.index = parent.childCount++;
            if (frame.object) {
                node.nameStart = frame.keyStart;
                node.nameLength = frame.keyLength;
            }
        }
        m_tree.nodes.push_back(node);
        return int(m_tree.nodes.size()) - 1;
    }

    void scalar(qint64 start, qint64 end)
    {
        const int node = addNode(StructureNode::Kind::Scalar, start);
        m_tree.nodes[size_t(node)].end = end;
        m_i = end;
        m_lastEnd = end;
    }

    // A value starts at m_i (after spaces). Containers are pushed; scalars are consumed.
    void parseValue()
    {
        const qint64 start = m_i;
        const char c = at(m_i);
        if (c == '{' || c == '[') {
            const int node = addNode(c == '{' ? StructureNode::Kind::Object : StructureNode::Kind::Array, start);
            ++m_i;
            m_lastEnd = m_i;
            m_stack.push_back({node, c == '{', State::Start});
        } else if (c == '"' || c == '\'') {
            bool terminated = false;
            const qint64 end = scanString(m_text, start, m_size, c, terminated);
            if (!terminated)
                error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unterminated string: the closing quote is missing")));
            else if (c == '\'')
                error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Strings must be in double quotes")));
            scalar(start, end);
        } else if (c == '-' || isDigit(c)) {
            qint64 end = start;
            while (end < m_size && isNumberChar(at(end)))
                ++end;
            if (!isValidNumber(m_text.sliced(start, end - start)))
                error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Invalid number")));
            scalar(start, end);
        } else if (isWordStart(c)) {
            qint64 end = start;
            while (end < m_size && isWordChar(at(end)))
                ++end;
            const QByteArrayView word = m_text.sliced(start, end - start);
            if (word != "true" && word != "false" && word != "null")
                error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Strings must be in double quotes")));
            scalar(start, end);
        } else {
            error(m_i, 1, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unexpected character")));
            ++m_i;
            m_lastEnd = m_i;
            if (!m_stack.empty())
                m_stack.back().state = State::Value; // try again with the next character
        }
    }

    bool closes(char c, const Frame &frame) const { return c == (frame.object ? '}' : ']'); }
    static bool isClosing(char c) { return c == '}' || c == ']'; }
    static bool startsValue(char c)
    {
        return c == '"' || c == '\'' || c == '{' || c == '[' || c == '-' || isDigit(c) || isWordStart(c);
    }

    void close()
    {
        m_tree.nodes[size_t(m_stack.back().node)].end = m_i + 1;
        ++m_i;
        m_lastEnd = m_i;
        m_stack.pop_back();
    }

    // The closing bracket is missing: the container ends after its last token.
    void closeMissing()
    {
        const Frame &frame = m_stack.back();
        error(m_lastEnd, 0, frame.object ? message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Missing }")) : message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Missing ]")));
        StructureNode &node = m_tree.nodes[size_t(frame.node)];
        node.end = std::max(node.start + 1, m_lastEnd);
        node.closed = false;
        m_stack.pop_back();
    }

    void step()
    {
        skipSpace();
        if (m_i >= m_size) {
            closeMissing();
            return;
        }
        Frame &frame = m_stack.back();
        const char c = at(m_i);
        switch (frame.state) {
        case State::Start:
            if (closes(c, frame))
                close();
            else if (isClosing(c))
                closeMissing();
            else
                frame.state = frame.object ? State::Key : State::Value;
            return;

        case State::Key:
            if (c == '"' || c == '\'') {
                bool terminated = false;
                const qint64 end = scanString(m_text, m_i, m_size, c, terminated);
                if (!terminated)
                    error(m_i, end - m_i, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unterminated string: the closing quote is missing")));
                else if (c == '\'')
                    error(m_i, end - m_i, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Keys must be in double quotes")));
                frame.keyStart = m_i + 1;
                frame.keyLength = int(std::max<qint64>(0, (terminated ? end - 1 : end) - frame.keyStart));
                m_i = m_lastEnd = end;
                frame.state = State::Colon;
            } else if (isWordStart(c) || isDigit(c)) {
                qint64 end = m_i;
                while (end < m_size && isWordChar(at(end)))
                    ++end;
                error(m_i, end - m_i, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Keys must be in double quotes")));
                frame.keyStart = m_i;
                frame.keyLength = int(end - m_i);
                m_i = m_lastEnd = end;
                frame.state = State::Colon;
            } else if (closes(c, frame)) {
                close(); // after a trailing comma (reported there)
            } else if (isClosing(c)) {
                closeMissing();
            } else if (c == '{' || c == '[') {
                error(m_i, 0, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Key expected")));
                frame.keyStart = -1;
                frame.keyLength = 0;
                frame.state = State::Value;
            } else if (c == ',') {
                error(m_i, 0, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Key expected")));
                m_lastEnd = ++m_i;
            } else {
                error(m_i, 1, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unexpected character")));
                m_lastEnd = ++m_i;
            }
            return;

        case State::Colon:
            if (c == ':') {
                m_lastEnd = ++m_i;
            } else {
                error(m_lastEnd, 0, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Missing colon")));
            }
            frame.state = State::Value;
            return;

        case State::Value:
            if (isClosing(c) || c == ',') {
                error(m_lastEnd, 0, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Value expected")));
                frame.state = State::After;
                return;
            }
            frame.state = State::After; // before parseValue(): it may push and invalidate `frame`
            parseValue();
            return;

        case State::After:
            if (c == ',') {
                const qint64 comma = m_i;
                m_lastEnd = ++m_i;
                skipSpace();
                Frame &current = m_stack.back();
                if (m_i < m_size && closes(at(m_i), current)) {
                    if (!m_options.allowTrailingCommas)
                        error(comma, 1, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Trailing comma: no value follows")));
                    close();
                    return;
                }
                current.state = current.object ? State::Key : State::Value;
            } else if (closes(c, frame)) {
                close();
            } else if (isClosing(c)) {
                closeMissing();
            } else if (startsValue(c)) {
                error(m_lastEnd, 0, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Missing comma")));
                frame.state = frame.object ? State::Key : State::Value;
            } else {
                error(m_i, 1, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "Unexpected character")));
                m_lastEnd = ++m_i;
            }
            return;
        }
    }

    QByteArrayView m_text;
    qint64 m_size;
    const std::atomic_bool &m_cancelled;
    StructureTree &m_tree;
    const JsonFormat::Options m_options;
    std::vector<Frame> m_stack;
    qint64 m_i = 0;
    qint64 m_lastEnd = 0; // end of the last token: where a missing character belongs
};

} // namespace

int JsonFormat::detect(const QString &fileName, QByteArrayView head) const
{
    static const QStringList jsonSuffixes{QStringLiteral("json"), QStringLiteral("jsonc"), QStringLiteral("geojson"),
                                          QStringLiteral("webmanifest"), QStringLiteral("har")};
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (jsonSuffixes.contains(suffix))
        return 100;
    // .conf files and files without an extension: look at the content.
    static const QStringList sniffed{QString(), QStringLiteral("conf"), QStringLiteral("cfg"), QStringLiteral("config")};
    if (!sniffed.contains(suffix))
        return 0;
    qsizetype i = 0;
    if (head.startsWith("\xEF\xBB\xBF"))
        i = 3;
    auto skip = [&] {
        while (i < head.size() && QByteArrayView(" \t\r\n").contains(head[i]))
            ++i;
    };
    skip();
    if (i >= head.size())
        return 0;
    if (head[i] == '{') {
        ++i;
        skip();
        return i < head.size() && (head[i] == '"' || head[i] == '}') ? 60 : 0;
    }
    if (head[i] == '[') { // "[section]" is INI
        ++i;
        skip();
        if (i >= head.size())
            return 0;
        const char c = head[i];
        if (c == '{' || c == '[' || c == '"' || c == ']' || c == '-' || isDigit(c))
            return 60;
        return head.sliced(i).startsWith("true") || head.sliced(i).startsWith("false") || head.sliced(i).startsWith("null")
                   ? 50
                   : 0;
    }
    return 0;
}

SyntaxHighlighter *JsonFormat::createHighlighter() const
{
    return new JsonHighlighter;
}

StructureTree JsonFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    const Options options = this->options();
    Parser(text, cancelled, tree, options).run();
    if (options.warnDuplicateKeys && !cancelled)
        addDuplicateNameWarnings(tree, text, message(QT_TRANSLATE_NOOP("wplus::JsonFormat", "The key \"%1\" is used twice in this object")),
                                 kMaxErrors);
    return tree;
}

JsonFormat::Options JsonFormat::options() const
{
    return {m_allowComments, m_allowTrailingCommas, m_warnDuplicateKeys};
}

void JsonFormat::setOptions(const Options &options)
{
    m_allowComments = options.allowComments;
    m_allowTrailingCommas = options.allowTrailingCommas;
    m_warnDuplicateKeys = options.warnDuplicateKeys;
}

void JsonFormat::formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const
{
    const auto isOpening = [&](const Token &token) {
        return token.kind == TokenKind::Bracket && (line[token.start] == '{' || line[token.start] == '[');
    };
    const auto isClosing = [&](const Token &token) {
        return token.kind == TokenKind::Bracket && (line[token.start] == '}' || line[token.start] == ']');
    };
    // Adds a break unless only blanks come before it (the line starts there anyway)
    // or after it (the line ends there).
    const auto add = [&](qsizetype offset, int depth) {
        qsizetype rest = offset;
        while (rest < line.size() && (line[rest] == ' ' || line[rest] == '\t'))
            ++rest;
        qsizetype before = 0;
        while (before < offset && (line[before] == ' ' || line[before] == '\t'))
            ++before;
        if (before >= offset || rest >= line.size())
            return;
        if (!breaks.empty() && breaks.back().offset == offset) {
            breaks.back().depth = depth;
            return;
        }
        breaks.push_back({offset, depth});
    };
    // Is the first non-blank byte at `offset` (or later) the start of `token`?
    const auto onlyBlanksUntil = [&](qsizetype offset, const Token &token) {
        for (qsizetype i = offset; i < token.start; ++i) {
            if (line[i] != ' ' && line[i] != '\t')
                return false;
        }
        return true;
    };

    int depth = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token &token = tokens[i];
        if (isOpening(token)) {
            ++depth;
            // "{}" and "[]" stay on one row.
            if (i + 1 < tokens.size() && isClosing(tokens[i + 1]) && onlyBlanksUntil(token.start + 1, tokens[i + 1])) {
                --depth;
                ++i;
                continue;
            }
            add(token.start + 1, depth);
        } else if (isClosing(token)) {
            --depth;
            add(token.start, depth);
        } else if (token.kind == TokenKind::Punctuation && line[token.start] == ',') {
            add(token.start + 1, depth);
        }
    }
}

namespace {

// Is the end of `before` inside a string? (Counts unescaped quotes in the line.)
bool insideString(QByteArrayView before)
{
    bool inside = false;
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (before[i] == '\\' && inside)
            ++i;
        else if (before[i] == '"')
            inside = !inside;
    }
    return inside;
}

QByteArrayView trimmedRight(QByteArrayView bytes)
{
    while (!bytes.isEmpty() && (bytes.back() == ' ' || bytes.back() == '\t'))
        bytes.chop(1);
    return bytes;
}

QByteArrayView restOfLine(QByteArrayView after)
{
    const qsizetype end = after.indexOf('\n');
    QByteArrayView line = end < 0 ? after : after.first(end);
    if (line.endsWith('\r'))
        line.chop(1);
    return line;
}

char firstNonBlank(QByteArrayView bytes)
{
    for (const char c : bytes) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return c;
    }
    return 0;
}

// Brackets and quotes are only closed where nothing sticks to the caret on the right.
bool freeAfter(QByteArrayView after)
{
    const char c = after.isEmpty() ? 0 : after.front();
    return c == 0 || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ':' || c == '}' || c == ']';
}

bool endsWithValue(QByteArrayView line)
{
    if (line.isEmpty())
        return false;
    const char c = line.back();
    return c == '"' || c == '}' || c == ']' || isDigit(c) || line.endsWith("true") || line.endsWith("false")
           || line.endsWith("null");
}

} // namespace

std::optional<TypingAction> JsonFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    if (insideString(context.before)) {
        if (character == U'"' && next == '"') // the closing quote that was inserted: step over it
            return TypingAction{"\"", -1, 1, 0};
        return std::nullopt;
    }
    // A space after the ": " that is there already (typed by habit after the colon) is not doubled.
    if (character == U' ' && context.before.endsWith(": ") && next != ' '
        && trimmedRight(context.before.chopped(2)).endsWith('"'))
        return TypingAction{QByteArray(), -1, 0, 0};
    switch (character) {
    case U'{':
    case U'[':
        if (!freeAfter(after))
            return std::nullopt;
        return TypingAction{character == U'{' ? "{}" : "[]", 1, 0, 0};
    case U'"':
        if (!freeAfter(after))
            return std::nullopt;
        return TypingAction{"\"\"", 1, 0, 0};
    case U'}':
    case U']':
    case U',':
        if (next == char(character))
            return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
        return std::nullopt;
    case U':':
        if (next == ':')
            return TypingAction{":", -1, 1, 0};
        if (trimmedRight(context.before).endsWith('"') && next != ' ') // after a key: "key": value
            return TypingAction{": ", -1, 0, 0};
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

std::optional<TypingAction> JsonFormat::newline(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    qsizetype indentLength = 0;
    while (indentLength < before.size() && (before[indentLength] == ' ' || before[indentLength] == '\t'))
        ++indentLength;
    const QByteArray indent = before.first(indentLength).toByteArray();
    const QByteArray deeper = indent + context.indentUnit.toByteArray();
    const QByteArray lineEnding = context.lineEnding.toByteArray();
    const QByteArrayView line = trimmedRight(before);
    const QByteArrayView rest = restOfLine(context.after);
    if (insideString(before)) {
        // Before the closing quote at the end of the line ("name": "Max|"): JSON strings hold no
        // line breaks, so Enter steps out of the value and goes on as after it.
        const QByteArrayView closing = trimmedRight(rest);
        if (closing == "\"" || closing == "\",") {
            // A value (after ':' or in an array) gets the comma for the next entry, a key does not.
            qsizetype open = -1;
            for (qsizetype i = 0; i < before.size(); ++i) {
                if (before[i] == '\\' && open >= 0)
                    ++i;
                else if (before[i] == '"')
                    open = open >= 0 ? -1 : i;
            }
            const QByteArrayView lead = trimmedRight(before.first(std::max<qsizetype>(open, 0)));
            const bool value = lead.endsWith(':') || lead.endsWith('[') || lead.endsWith(',');
            const QByteArrayView next = context.after.sliced(rest.size());
            const bool comma = closing == "\"" && value && indentLength > 0 && firstNonBlank(next) != ',';
            return TypingAction{closing.toByteArray() + (comma ? "," : "") + lineEnding + indent, -1, rest.size(), 0};
        }
        return TypingAction{lineEnding + indent, -1, 0, 0};
    }

    // After an opening bracket: one level deeper; "{|}" opens a block.
    if (line.endsWith('{') || line.endsWith('[')) {
        const char closing = line.endsWith('{') ? '}' : ']';
        if (firstNonBlank(rest) == closing) {
            const QByteArray text = lineEnding + deeper + lineEnding + indent;
            return TypingAction{text, lineEnding.size() + deeper.size(), 0, 0};
        }
        return TypingAction{lineEnding + deeper, -1, 0, 0};
    }

    // After a value inside an object or array (indented), at the end of the line: a new
    // entry follows, so it needs a comma - unless one is already there.
    if (indentLength > 0 && trimmedRight(rest).isEmpty() && endsWithValue(line) && firstNonBlank(context.after) != ',')
        return TypingAction{"," + lineEnding + indent, -1, 0, 0};
    return TypingAction{lineEnding + indent, -1, 0, 0};
}

std::optional<TypingAction> JsonFormat::backspace(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    if (before.isEmpty() || after.isEmpty())
        return std::nullopt;
    const char left = before.back();
    const char right = after.front();
    const bool emptyPair = (left == '{' && right == '}') || (left == '[' && right == ']')
                           || (left == '"' && right == '"' && insideString(before));
    if (!emptyPair)
        return std::nullopt;
    return TypingAction{QByteArray(), -1, 1, 1}; // both characters go
}

namespace {

// Where the string the caret is in starts (its opening quote), or -1 outside strings.
qsizetype openingQuote(QByteArrayView before)
{
    qsizetype quote = -1;
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (before[i] == '\\' && quote >= 0)
            ++i;
        else if (before[i] == '"')
            quote = quote >= 0 ? -1 : i;
    }
    return quote;
}

char lastNonBlank(QByteArrayView bytes)
{
    for (qsizetype i = bytes.size() - 1; i >= 0; --i) {
        if (bytes[i] != ' ' && bytes[i] != '\t' && bytes[i] != '\r' && bytes[i] != '\n')
            return bytes[i];
    }
    return 0;
}

// What a sibling object holds: its keys in order, and the kind of each value.
enum class ValueKind { String, Number, Boolean, Null, Object, Array };

struct KeyStats
{
    int siblings = 0;      // sibling objects that have the key
    int elsewhere = 0;     // other objects in the file that have it
    int order = 0;         // first appearance among the siblings
    std::map<ValueKind, int> kinds;
};

ValueKind kindOf(const StructureNode &node, const std::function<QByteArray(qint64, qint64)> &read)
{
    switch (node.kind) {
    case StructureNode::Kind::Object:
        return ValueKind::Object;
    case StructureNode::Kind::Array:
        return ValueKind::Array;
    default:
        break;
    }
    const QByteArray first = read(node.start, 1);
    if (first == "\"")
        return ValueKind::String;
    if (first == "t" || first == "f")
        return ValueKind::Boolean;
    if (first == "n")
        return ValueKind::Null;
    return ValueKind::Number;
}

ValueKind mostCommon(const std::map<ValueKind, int> &kinds)
{
    ValueKind best = ValueKind::String;
    int count = -1;
    for (const auto &[kind, n] : kinds) {
        if (n > count) {
            best = kind;
            count = n;
        }
    }
    return best;
}

// The placeholder of a value, and where the caret goes in it.
std::pair<QByteArray, qsizetype> placeholder(ValueKind kind)
{
    switch (kind) {
    case ValueKind::String: return {"\"\"", 1};
    case ValueKind::Number: return {"0", 0};
    case ValueKind::Boolean: return {"false", 0};
    case ValueKind::Null: return {"null", 0};
    case ValueKind::Object: return {"{}", 1};
    case ValueKind::Array: return {"[]", 1};
    }
    return {"\"\"", 1};
}

// The direct children of `parent` (nodes are in document order, children follow their parent).
template<typename F>
void forEachChild(const std::vector<StructureNode> &nodes, int parent, int &budget, F &&visit)
{
    const qint64 end = nodes[size_t(parent)].end;
    for (size_t i = size_t(parent) + 1; i < nodes.size() && nodes[i].start < end && budget > 0; ++i, --budget) {
        if (nodes[i].parent == parent)
            visit(int(i));
    }
}

} // namespace

CompletionResult JsonFormat::completeWith(const CompletionRequest &request, const CompletionHints *hints) const
{
    CompletionResult result;
    if (!request.tree || request.container < 0)
        return result;
    const auto &nodes = request.tree->nodes;
    const StructureNode &container = nodes[size_t(request.container)];
    const QByteArrayView before = request.before;
    const bool asked = request.typed == 0;
    const auto read = request.read;
    const auto name = [&](const StructureNode &node) { return read(node.nameStart, node.nameLength); };
    int budget = kMaxScannedNodes;

    // ---- a new entry in an array of objects, with the keys its siblings have
    if (container.kind == StructureNode::Kind::Array) {
        const char previous = lastNonBlank(before);
        if (openingQuote(before) >= 0 || !(asked && (previous == ',' || previous == '[')))
            return result; // after a typed comma the grey preview offers the entry (suggestInline)
        std::map<QByteArray, KeyStats> keys;
        int objects = 0;
        int order = 0;
        forEachChild(nodes, request.container, budget, [&](int child) {
            if (nodes[size_t(child)].kind != StructureNode::Kind::Object)
                return;
            ++objects;
            forEachChild(nodes, child, budget, [&](int member) {
                KeyStats &stats = keys[name(nodes[size_t(member)])];
                if (stats.siblings++ == 0)
                    stats.order = order++;
                stats.kinds[kindOf(nodes[size_t(member)], read)]++;
            });
        });
        if (objects == 0 || keys.empty())
            return result;
        std::vector<std::pair<QByteArray, KeyStats>> ordered(keys.begin(), keys.end());
        std::sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) { return a.second.order < b.second.order; });
        CompletionItem item;
        QStringList names;
        item.text = "{";
        if (trimmedRight(before).endsWith(',') && before.endsWith(',') && !request.after.startsWith(' '))
            item.text.prepend(' '); // right after the comma: ", {...}"
        for (size_t i = 0; i < ordered.size(); ++i) {
            const auto &[key, stats] = ordered[i];
            names << QString::fromUtf8(key);
            const auto [value, caret] = placeholder(mostCommon(stats.kinds));
            item.text += (i ? ", \"" : "\"") + key + "\": ";
            if (i == 0) {
                item.caret = item.text.size() + caret;
                item.selectLength = caret == 0 ? value.size() : 0; // a number etc. is selected, so typing replaces it
            }
            item.text += value;
        }
        item.text += "}";
        item.label = QCoreApplication::translate("wplus::JsonFormat", "New entry: %1").arg(names.join(QStringLiteral(", ")));
        item.detail = QCoreApplication::translate("wplus::JsonFormat", "like the %n entries before", nullptr, objects);
        result.items.push_back(item);
        return result;
    }
    if (container.kind != StructureNode::Kind::Object)
        return result;

    // ---- a key: the text typed so far, and is the caret at a key position?
    const qsizetype quote = openingQuote(before);
    qsizetype prefixStart = quote >= 0 ? quote : before.size();
    if (quote < 0) {
        while (prefixStart > 0 && isWordChar(before[prefixStart - 1]))
            --prefixStart;
    }
    const char previous = lastNonBlank(before.first(prefixStart));
    if (previous == ':' && hints) { // a value: what the schema allows for this key
        static const QRegularExpression keyBefore(QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\"\\s*:\\s*$"));
        const QRegularExpressionMatch m = keyBefore.match(QString::fromUtf8(before.first(prefixStart)));
        if (!m.hasMatch())
            return result;
        const QString typed = QString::fromUtf8(before.sliced(prefixStart + (quote >= 0 ? 1 : 0))).toLower();
        for (const CompletionHint &hint : (*hints)(request.container, m.captured(1))) {
            if (!typed.isEmpty() && !hint.text.toLower().contains(typed))
                continue;
            CompletionItem item;
            item.label = hint.kind == CompletionHint::Kind::String ? QStringLiteral("\"%1\"").arg(hint.text) : hint.text;
            item.detail = hint.detail;
            item.text = hint.kind == CompletionHint::Kind::String ? JsonDataConverter::quoted(hint.text)
                        : hint.kind == CompletionHint::Kind::Null ? QByteArray("null")
                                                                  : hint.text.toUtf8();
            result.items.push_back(item);
        }
        result.replaceBefore = before.size() - prefixStart;
        result.replaceAfter = quote >= 0 && request.after.startsWith('"') ? 1 : 0;
        return result;
    }
    if (previous != 0 && previous != '{' && previous != ',')
        return result; // a value, not a key
    const QByteArray prefix = before.sliced(prefixStart + (quote >= 0 ? 1 : 0)).toByteArray();
    if (!asked && quote < 0 && prefix.isEmpty())
        return result;
    if (!asked && request.typed != U'"' && !isWordChar(char(request.typed < 128 ? request.typed : 'a')))
        return result;

    // Keys already in this object (except the one being typed) are not offered again.
    QSet<QByteArray> present;
    forEachChild(nodes, request.container, budget, [&](int member) {
        const StructureNode &node = nodes[size_t(member)];
        if (node.nameStart >= 0 && !(node.nameStart <= request.offset && request.offset <= node.nameStart + node.nameLength))
            present.insert(name(node));
    });

    std::map<QByteArray, KeyStats> keys;
    // The schema's keys, with their descriptions.
    std::vector<CompletionHint> keyHints = hints ? (*hints)(request.container, QString()) : std::vector<CompletionHint>();
    std::map<QByteArray, const CompletionHint *> hinted;
    for (const CompletionHint &hint : keyHints) {
        const QByteArray key = hint.text.toUtf8();
        hinted[key] = &hint;
        keys[key];
    }
    int siblings = 0;
    int order = 0;
    if (container.parent >= 0 && nodes[size_t(container.parent)].kind == StructureNode::Kind::Array) {
        forEachChild(nodes, container.parent, budget, [&](int child) {
            if (child == request.container || nodes[size_t(child)].kind != StructureNode::Kind::Object)
                return;
            ++siblings;
            forEachChild(nodes, child, budget, [&](int member) {
                KeyStats &stats = keys[name(nodes[size_t(member)])];
                if (stats.siblings++ == 0)
                    stats.order = order++;
                stats.kinds[kindOf(nodes[size_t(member)], read)]++;
            });
        });
    }
    for (size_t i = 0; i < nodes.size() && budget > 0; ++i, --budget) {
        const StructureNode &node = nodes[i];
        if (node.nameStart >= 0 && node.parent != request.container) {
            KeyStats &stats = keys[name(node)];
            if (stats.siblings == 0)
                stats.kinds[kindOf(node, read)]++;
            ++stats.elsewhere;
        }
    }

    struct Candidate
    {
        QByteArray key;
        const KeyStats *stats;
        bool startsWith;
        const CompletionHint *hint;
    };
    std::vector<Candidate> candidates;
    const QByteArray lowered = prefix.toLower();
    for (const auto &[key, stats] : keys) {
        if (present.contains(key) || key.isEmpty())
            continue;
        const QByteArray lowerKey = key.toLower();
        if (!lowered.isEmpty() && !lowerKey.contains(lowered))
            continue;
        if (key == prefix)
            continue; // typed completely already
        const auto hint = hinted.find(key);
        candidates.push_back({key, &stats, lowerKey.startsWith(lowered), hint == hinted.end() ? nullptr : hint->second});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        if (a.startsWith != b.startsWith)
            return a.startsWith;
        if ((a.hint != nullptr) != (b.hint != nullptr)) // the schema's keys first, required ones at the top
            return a.hint != nullptr;
        if (a.hint && a.hint->preferred != b.hint->preferred)
            return a.hint->preferred;
        if (a.stats->siblings != b.stats->siblings)
            return a.stats->siblings > b.stats->siblings;
        if (a.stats->siblings > 0 && a.stats->order != b.stats->order)
            return a.stats->order < b.stats->order;
        if (a.stats->elsewhere != b.stats->elsewhere)
            return a.stats->elsewhere > b.stats->elsewhere;
        return a.key < b.key;
    });
    if (candidates.size() > 50)
        candidates.resize(50);

    // A key that is complete already (`"na|": ...`) only gets its name replaced.
    const QByteArrayView after = request.after;
    bool hasColon = false;
    if (quote >= 0 && after.startsWith('"')) {
        result.replaceAfter = 1;
        qsizetype i = 1;
        while (i < after.size() && (after[i] == ' ' || after[i] == '\t'))
            ++i;
        hasColon = i < after.size() && after[i] == ':';
    }
    result.replaceBefore = before.size() - prefixStart;
    for (const Candidate &candidate : candidates) {
        CompletionItem item;
        item.label = QString::fromUtf8(candidate.key);
        item.detail = candidate.hint ? candidate.hint->detail
                      : candidate.stats->siblings > 0
                          ? QCoreApplication::translate("wplus::JsonFormat", "in %1 of %2 entries")
                                .arg(candidate.stats->siblings)
                                .arg(siblings)
                          : QCoreApplication::translate("wplus::JsonFormat", "in this file");
        item.text = "\"" + candidate.key + "\"";
        if (!hasColon) {
            const auto [value, caret] = placeholder(mostCommon(candidate.stats->kinds));
            item.text += ": ";
            if (value == "\"\"" || value == "{}" || value == "[]") {
                item.caret = item.text.size() + caret;
                item.text += value;
            }
        }
        result.items.push_back(item);
    }
    return result;
}

namespace {

// "user 007" -> {"user ", 7, ""} with width 3; nullopt if there is no number.
struct Numbered
{
    QByteArray prefix;
    qint64 number = 0;
    QByteArray suffix;
    int width = 0; // digits, for zero padding
};

std::optional<Numbered> numbered(const QByteArray &text)
{
    qsizetype end = text.size();
    while (end > 0 && !isDigit(text[end - 1]))
        --end;
    qsizetype start = end;
    while (start > 0 && isDigit(text[start - 1]))
        --start;
    if (start == end || end - start > 15)
        return std::nullopt;
    return Numbered{text.left(start), text.mid(start, end - start).toLongLong(), text.mid(end), int(end - start)};
}

const QList<QList<QByteArray>> kOrdinals = {
    {"first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth", "ninth", "tenth"},
    {"erste", "zweite", "dritte", "vierte", "fünfte", "sechste", "siebte", "achte", "neunte", "zehnte"},
    {"erster", "zweiter", "dritter", "vierter", "fünfter", "sechster", "siebter", "achter", "neunter", "zehnter"},
    {"one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten"},
    {"eins", "zwei", "drei", "vier", "fünf", "sechs", "sieben", "acht", "neun", "zehn"},
};

bool isString(const QByteArray &value)
{
    return value.size() >= 2 && value.startsWith('"') && value.endsWith('"');
}

} // namespace

QByteArray JsonFormat::predictNext(const QList<QByteArray> &values)
{
    if (values.size() < 2)
        return {};
    // Numbers in steps: 1, 2, 3 -> 4; 10, 20 -> 30.
    bool numbers = true;
    for (const QByteArray &value : values)
        numbers = numbers && !value.isEmpty() && std::all_of(value.begin(), value.end(), [](char c) { return isDigit(c) || c == '-'; });
    if (numbers) {
        const qint64 step = values.last().toLongLong() - values[values.size() - 2].toLongLong();
        bool even = step != 0;
        for (qsizetype i = 1; i < values.size() && even; ++i)
            even = values[i].toLongLong() - values[i - 1].toLongLong() == step;
        if (even)
            return QByteArray::number(values.last().toLongLong() + step);
    }
    if (std::all_of(values.begin(), values.end(), isString)) {
        QList<QByteArray> texts;
        for (const QByteArray &value : values)
            texts << value.mid(1, value.size() - 2);
        // Numbered texts: "user 1", "user 2" -> "user 3"; "item-007" -> "item-008".
        QList<Numbered> parts;
        for (const QByteArray &text : texts) {
            if (const auto part = numbered(text))
                parts << *part;
        }
        if (parts.size() == texts.size()) {
            const qint64 step = parts.last().number - parts[parts.size() - 2].number;
            bool even = step != 0;
            for (qsizetype i = 1; i < parts.size() && even; ++i)
                even = parts[i].prefix == parts[0].prefix && parts[i].suffix == parts[0].suffix
                       && parts[i].number - parts[i - 1].number == step;
            if (even) {
                const Numbered &last = parts.last();
                const bool padded = last.width > 1 && texts.last().mid(last.prefix.size()).startsWith('0');
                QByteArray number = QByteArray::number(last.number + step);
                if (padded)
                    number = number.rightJustified(last.width, '0');
                return '"' + last.prefix + number + last.suffix + '"';
            }
        }
        // Ordinals: "first", "second", "third" -> "fourth" (also German).
        for (const QList<QByteArray> &list : kOrdinals) {
            const qsizetype first = list.indexOf(texts[0].toLower());
            if (first < 0 || first + texts.size() >= list.size())
                continue;
            bool sequence = true;
            for (qsizetype i = 0; i < texts.size() && sequence; ++i)
                sequence = texts[i].toLower() == list[first + i];
            if (sequence) {
                QByteArray next = list[first + texts.size()];
                if (!texts.last().isEmpty() && texts.last()[0] >= 'A' && texts.last()[0] <= 'Z')
                    next[0] = char(next[0] - 'a' + 'A');
                return '"' + next + '"';
            }
        }
    }
    // A value most siblings share: false, "active", ...
    QMap<QByteArray, int> counts;
    for (const QByteArray &value : values)
        ++counts[value];
    for (auto it = counts.begin(); it != counts.end(); ++it) {
        if (it.value() >= 2 && it.value() * 3 >= values.size() * 2)
            return it.key();
    }
    return {};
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

std::optional<InlineSuggestion> JsonFormat::suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const
{
    if (!request.tree || request.container < 0)
        return std::nullopt;
    const auto &nodes = request.tree->nodes;
    if (nodes[size_t(request.container)].kind != StructureNode::Kind::Object)
        return std::nullopt;
    // Where a key goes: after '{' or ',' (or at the start of the line) only blanks, maybe a quote
    // and a partly typed key; nothing after the caret on the line but blanks, '}' or ','.
    const QByteArrayView before = request.before;
    bool inside = false;
    qsizetype last = -1; // the last '{' or ',' outside strings
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (before[i] == '\\' && inside)
            ++i;
        else if (before[i] == '"')
            inside = !inside;
        else if (!inside && (before[i] == '{' || before[i] == ',' || before[i] == ':'))
            last = before[i] == ':' ? -2 - i : i;
    }
    if (last <= -2)
        return std::nullopt; // after a colon: a value
    QByteArrayView tail = before.sliced(last + 1).trimmed();
    QByteArrayView rest = request.after.first(std::min<qsizetype>(request.after.size(), std::max<qsizetype>(0, request.after.indexOf('\n'))));
    if (request.after.indexOf('\n') < 0)
        rest = request.after;
    const bool quoteAfter = rest.startsWith('"');
    QByteArrayView restAfterQuote = quoteAfter ? rest.sliced(1) : rest;
    if (!restAfterQuote.trimmed().isEmpty() && !restAfterQuote.trimmed().startsWith('}') && !restAfterQuote.trimmed().startsWith(','))
        return std::nullopt;
    if (!tail.isEmpty() && !tail.startsWith('"'))
        return std::nullopt;
    const QString typed = tail.isEmpty() ? QString() : QString::fromUtf8(tail.sliced(1));
    if (typed.contains(QLatin1Char('"')))
        return std::nullopt;
    QSet<QString> present;
    int budget = kMaxScannedNodes;
    forEachChild(nodes, request.container, budget, [&](int member) {
        const StructureNode &node = nodes[size_t(member)];
        if (node.nameStart >= 0)
            present.insert(QString::fromUtf8(request.read(node.nameStart, node.nameLength)));
    });
    const std::vector<CompletionHint> keys = hints(request.container, QString());
    if (tail.isEmpty()) { // nothing typed: the next required key, on a line of its own
        if (!before.trimmed().isEmpty())
            return std::nullopt;
        const CompletionHint *hint = firstRequired(keys, present);
        if (!hint)
            return std::nullopt;
        return InlineSuggestion{"\"" + hint->text.toUtf8() + "\": ", 0};
    }
    const CompletionHint *hint = bestHint(keys, typed, present);
    if (!hint)
        return std::nullopt;
    // "na| -> "name": ; an auto-closed quote after the caret is taken over.
    return InlineSuggestion{hint->text.mid(typed.size()).toUtf8() + "\": ", quoteAfter ? 1 : 0};
}

std::optional<InlineSuggestion> JsonFormat::suggestInline(const CompletionRequest &request) const
{
    if (!request.tree || request.container < 0)
        return std::nullopt;
    const auto &nodes = request.tree->nodes;
    const StructureNode &container = nodes[size_t(request.container)];
    const QByteArrayView before = request.before;
    const auto read = request.read;
    int budget = kMaxScannedNodes;
    const auto text = [&](const StructureNode &node) { return read(node.start, node.end - node.start); };
    const auto keyOf = [&](const StructureNode &node) { return read(node.nameStart, node.nameLength); };

    // The values of `key` in the objects of `array`, in order (the last 50).
    const auto siblingValues = [&](int array, const QByteArray &key, int skip) {
        QList<QByteArray> values;
        forEachChild(nodes, array, budget, [&](int child) {
            if (child == skip || nodes[size_t(child)].kind != StructureNode::Kind::Object)
                return;
            forEachChild(nodes, child, budget, [&](int member) {
                if (keyOf(nodes[size_t(member)]) == key)
                    values << text(nodes[size_t(member)]);
            });
        });
        return values.mid(std::max<qsizetype>(0, values.size() - 50));
    };

    // ---- the value of a key: `"id": |`, also partly typed (`"id": 1|`, `"name": "us|"`)
    if (container.kind == StructureNode::Kind::Object && container.parent >= 0
        && nodes[size_t(container.parent)].kind == StructureNode::Kind::Array) {
        // The last colon outside strings, and the key before it.
        qsizetype colon = -1;
        bool inside = false;
        for (qsizetype i = 0; i < before.size(); ++i) {
            if (before[i] == '\\' && inside)
                ++i;
            else if (before[i] == '"')
                inside = !inside;
            else if (!inside && before[i] == ':')
                colon = i;
            else if (!inside && (before[i] == ',' || before[i] == '{'))
                colon = -1;
        }
        if (colon > 0) {
            const QByteArrayView keyPart = trimmedRight(before.first(colon));
            const qsizetype keyStart = keyPart.endsWith('"') ? keyPart.first(keyPart.size() - 1).lastIndexOf('"') : -1;
            QByteArrayView typed = before.sliced(colon + 1);
            while (!typed.isEmpty() && (typed.front() == ' ' || typed.front() == '\t'))
                typed = typed.sliced(1);
            if (keyStart >= 0) {
                const QByteArray key = keyPart.sliced(keyStart + 1, keyPart.size() - keyStart - 2).toByteArray();
                const QByteArray next = predictNext(siblingValues(container.parent, key, request.container));
                if (!next.isEmpty()) {
                    // Inside a string Auto-Sign closed already: suggest only its inside.
                    if (inside && request.after.startsWith('"') && isString(next) && typed.startsWith('"')) {
                        const QByteArray inner = next.mid(1, next.size() - 2);
                        const QByteArrayView sofar = typed.sliced(1);
                        if (inner.startsWith(sofar) && inner.size() > sofar.size())
                            return InlineSuggestion{inner.mid(sofar.size()), 0};
                    } else if (next.startsWith(typed) && next.size() > typed.size()) {
                        return InlineSuggestion{next.mid(typed.size()), 0};
                    }
                }
            }
            return std::nullopt;
        }
    }

    // ---- a new entry in an array of objects, after a comma (or a line break after it)
    if (container.kind != StructureNode::Kind::Array || openingQuote(before) >= 0)
        return std::nullopt;
    const QByteArray look = read(std::max<qint64>(0, request.offset - 512), std::min<qint64>(512, request.offset));
    const char previous = lastNonBlank(look);
    const char next = firstNonBlank(request.after);
    if (previous != ',' || (next != ']' && next != '{' && next != 0))
        return std::nullopt;
    struct Key
    {
        QByteArray name;
        QList<QByteArray> values;
        std::map<ValueKind, int> kinds;
    };
    std::vector<Key> keys;
    int objects = 0;
    forEachChild(nodes, request.container, budget, [&](int child) {
        if (nodes[size_t(child)].kind != StructureNode::Kind::Object)
            return;
        ++objects;
        forEachChild(nodes, child, budget, [&](int member) {
            const QByteArray name = keyOf(nodes[size_t(member)]);
            auto it = std::find_if(keys.begin(), keys.end(), [&](const Key &k) { return k.name == name; });
            if (it == keys.end())
                it = keys.insert(keys.end(), Key{name, {}, {}});
            it->values << text(nodes[size_t(member)]);
            it->kinds[kindOf(nodes[size_t(member)], read)]++;
        });
    });
    if (objects == 0 || keys.empty())
        return std::nullopt;
    QByteArray entry = before.endsWith(',') ? " {" : "{";
    for (size_t i = 0; i < keys.size(); ++i) {
        QByteArray value = predictNext(keys[i].values.mid(std::max<qsizetype>(0, keys[i].values.size() - 50)));
        if (value.isEmpty())
            value = placeholder(mostCommon(keys[i].kinds)).first;
        entry += (i ? ", \"" : "\"") + keys[i].name + "\": " + value;
    }
    entry += '}';
    return InlineSuggestion{entry, 0};
}

QString JsonFormat::path(const StructureTree &tree, int node,
                         const std::function<QByteArray(qint64, qint64)> &read) const
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_$][A-Za-z0-9_$]*$"));
    QStringList parts;
    for (int i = node; i >= 0; i = tree.nodes[size_t(i)].parent) {
        const StructureNode &current = tree.nodes[size_t(i)];
        if (current.parent < 0)
            break;
        const StructureNode &parent = tree.nodes[size_t(current.parent)];
        if (parent.kind == StructureNode::Kind::Array) {
            parts.prepend(QStringLiteral("[%1]").arg(current.index));
        } else {
            const QString key = QString::fromUtf8(read(current.nameStart, current.nameLength));
            parts.prepend(identifier.match(key).hasMatch() ? QLatin1Char('.') + key
                                                           : QStringLiteral("['%1']").arg(key));
        }
    }
    return QLatin1Char('$') + parts.join(QString());
}

QString JsonPlugin::name() const
{
    return tr("JSON");
}

QString JsonPlugin::description() const
{
    return tr("Highlighting, error markers and structure for JSON files.");
}

void JsonPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    JsonFormat::Options options;
    options.allowComments = host.value(QStringLiteral("allowComments"), options.allowComments).toBool();
    options.allowTrailingCommas = host.value(QStringLiteral("allowTrailingCommas"), options.allowTrailingCommas).toBool();
    options.warnDuplicateKeys = host.value(QStringLiteral("warnDuplicateKeys"), options.warnDuplicateKeys).toBool();
    m_format.setOptions(options);
    host.addFormat(&m_format);
}

void JsonPlugin::setOptions(const JsonFormat::Options &options)
{
    if (options == m_format.options())
        return;
    m_format.setOptions(options);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("allowComments"), options.allowComments);
    m_host->setValue(QStringLiteral("allowTrailingCommas"), options.allowTrailingCommas);
    m_host->setValue(QStringLiteral("warnDuplicateKeys"), options.warnDuplicateKeys);
    // Open JSON documents are analyzed again.
    m_host->removeFormat(&m_format);
    m_host->addFormat(&m_format);
}

// Preferences > Plugins > JSON.
PluginSettingsPage *JsonPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    const JsonFormat::Options options = m_format.options();
    auto *comments = new QCheckBox(tr("Allow comments (// and /* */, as in JSONC)"), page);
    comments->setObjectName(QStringLiteral("jsonAllowComments"));
    comments->setChecked(options.allowComments);
    auto *commas = new QCheckBox(tr("Allow a comma after the last entry"), page);
    commas->setObjectName(QStringLiteral("jsonAllowTrailingCommas"));
    commas->setChecked(options.allowTrailingCommas);
    auto *duplicates = new QCheckBox(tr("Warn about a key used twice in one object"), page);
    duplicates->setObjectName(QStringLiteral("jsonWarnDuplicateKeys"));
    duplicates->setChecked(options.warnDuplicateKeys);
    auto *note = new QLabel(tr("Strict JSON (RFC 8259) allows neither comments nor a comma after the last entry; many "
                               "configuration files (VS Code, tsconfig) use them anyway."),
                            page);
    note->setWordWrap(true);
    auto *layout = new QVBoxLayout(page);
    for (QWidget *widget : std::initializer_list<QWidget *>{comments, commas, duplicates, note})
        layout->addWidget(widget);
    layout->addStretch();
    page->onApply([this, comments, commas, duplicates] {
        setOptions({comments->isChecked(), commas->isChecked(), duplicates->isChecked()});
    });
    return page;
}

void JsonPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
