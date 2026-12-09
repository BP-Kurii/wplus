#include "TomlParse.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>

namespace wplus::toml {

namespace {

constexpr size_t kMaxErrors = 1000;

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::TomlFormat", text);
}

bool isBlank(char c)
{
    return c == ' ' || c == '\t';
}

bool isBareChar(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// Where a scalar (number, boolean, date) ends.
bool endsScalar(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ']' || c == '}' || c == '#' || c == '=';
}

enum class Scalar : quint8 { Invalid, Bool, Integer, Float, Special, DateTime };

Scalar classify(QByteArrayView token)
{
    if (token == "true" || token == "false")
        return Scalar::Bool;
    static const QRegularExpression integer(QStringLiteral("^[+-]?(?:0|[1-9](?:_?\\d)*)$"));
    static const QRegularExpression radix(QStringLiteral("^0(?:x[0-9A-Fa-f](?:_?[0-9A-Fa-f])*|o[0-7](?:_?[0-7])*|b[01](?:_?[01])*)$"));
    static const QRegularExpression floating(QStringLiteral(
        "^[+-]?(?:0|[1-9](?:_?\\d)*)(?:\\.\\d(?:_?\\d)*(?:[eE][+-]?\\d(?:_?\\d)*)?|[eE][+-]?\\d(?:_?\\d)*)$"));
    static const QRegularExpression special(QStringLiteral("^[+-]?(?:inf|nan)$"));
    static const QRegularExpression dateTime(QStringLiteral(
        "^(?:\\d{4}-\\d{2}-\\d{2}(?:[Tt ]\\d{2}:\\d{2}(?::\\d{2}(?:\\.\\d+)?)?(?:[Zz]|[+-]\\d{2}:\\d{2})?)?"
        "|\\d{2}:\\d{2}(?::\\d{2}(?:\\.\\d+)?)?)$"));
    const QString text = QString::fromLatin1(token.toByteArray());
    if (integer.match(text).hasMatch() || radix.match(text).hasMatch())
        return Scalar::Integer;
    if (floating.match(text).hasMatch())
        return Scalar::Float;
    if (special.match(text).hasMatch())
        return Scalar::Special;
    if (dateTime.match(text).hasMatch())
        return Scalar::DateTime;
    return Scalar::Invalid;
}

// The end of a scalar starting at `i`; a date followed by " 07:32" goes on (1979-05-27 07:32:00).
qsizetype scalarEnd(QByteArrayView text, qsizetype i)
{
    const qsizetype start = i;
    while (i < text.size() && !endsScalar(text[i]))
        ++i;
    static const QRegularExpression date(QStringLiteral("^\\d{4}-\\d{2}-\\d{2}$"));
    if (i + 3 < text.size() && text[i] == ' ' && QChar(text[i + 1]).isDigit() && QChar(text[i + 2]).isDigit() && text[i + 3] == ':'
        && date.match(QString::fromLatin1(text.sliced(start, i - start).toByteArray())).hasMatch()) {
        ++i;
        while (i < text.size() && !endsScalar(text[i]))
            ++i;
    }
    return i;
}

TokenKind scalarKind(QByteArrayView token)
{
    switch (classify(token)) {
    case Scalar::Bool: return TokenKind::Boolean;
    case Scalar::Integer:
    case Scalar::Float:
    case Scalar::Special: return TokenKind::Number;
    case Scalar::DateTime: return TokenKind::Timestamp;
    case Scalar::Invalid: break;
    }
    return TokenKind::Invalid;
}

// The end of a one-line string starting at `i` (at its quote), after the closing quote;
// `closed` false when the line ends first.
qsizetype stringEnd(QByteArrayView text, qsizetype i, bool &closed)
{
    const char quote = text[i];
    for (++i; i < text.size() && text[i] != '\n'; ++i) {
        if (quote == '"' && text[i] == '\\') {
            ++i;
            continue;
        }
        if (text[i] == quote) {
            closed = true;
            return i + 1;
        }
    }
    closed = false;
    return i;
}

// A key: bare or quoted parts, joined by dots. Returns the end, or -1 when there is none.
qsizetype keyEnd(QByteArrayView line, qsizetype i)
{
    qsizetype end = -1;
    while (i < line.size()) {
        if (line[i] == '"' || line[i] == '\'') {
            bool closed = false;
            i = stringEnd(line, i, closed);
            if (!closed)
                return -1;
        } else if (isBareChar(line[i])) {
            while (i < line.size() && isBareChar(line[i]))
                ++i;
        } else {
            return -1;
        }
        end = i;
        qsizetype j = i;
        while (j < line.size() && isBlank(line[j]))
            ++j;
        if (j < line.size() && line[j] == '.') {
            ++j;
            while (j < line.size() && isBlank(line[j]))
                ++j;
            i = j;
            continue;
        }
        break;
    }
    return end;
}

void keyTokens(QByteArrayView line, qsizetype start, qsizetype end, std::vector<Token> &tokens)
{
    for (qsizetype i = start; i < end;) {
        if (line[i] == '.') {
            tokens.push_back({i, 1, TokenKind::Punctuation});
            ++i;
        } else if (isBlank(line[i])) {
            ++i;
        } else {
            qsizetype j = i;
            if (line[i] == '"' || line[i] == '\'') {
                bool closed = false;
                j = stringEnd(line, i, closed);
            } else {
                while (j < end && isBareChar(line[j]))
                    ++j;
            }
            tokens.push_back({i, j - i, TokenKind::Key});
            i = j;
        }
    }
}

// Values, arrays, inline tables and comments of a line from `i` on.
void valueTokens(QByteArrayView line, qsizetype i, std::vector<Token> &tokens)
{
    while (i < line.size()) {
        const char c = line[i];
        if (isBlank(c) || c == '\r' || c == '\n') {
            ++i;
        } else if (c == '#') {
            qsizetype end = line.size();
            while (end > i && (line[end - 1] == '\r' || line[end - 1] == '\n'))
                --end;
            tokens.push_back({i, end - i, TokenKind::Comment});
            return;
        } else if (line.sliced(i).startsWith("\"\"\"") || line.sliced(i).startsWith("'''")) {
            const QByteArrayView fence = line.sliced(i, 3);
            qsizetype close = line.indexOf(fence, i + 3);
            while (close >= 0 && close + 3 < line.size() && line[close + 3] == fence[0])
                ++close; // """a"""" ends with the last three quotes
            const qsizetype end = close < 0 ? line.size() : close + 3;
            tokens.push_back({i, end - i, TokenKind::String});
            i = end;
        } else if (c == '"' || c == '\'') {
            bool closed = false;
            const qsizetype end = stringEnd(line, i, closed);
            // A quoted key inside an inline table: { "a b" = 1 }
            qsizetype after = end;
            while (after < line.size() && isBlank(line[after]))
                ++after;
            const bool key = closed && after < line.size() && (line[after] == '=' || line[after] == '.');
            tokens.push_back({i, end - i, key ? TokenKind::Key : TokenKind::String});
            i = end;
        } else if (c == '[' || c == ']' || c == '{' || c == '}') {
            tokens.push_back({i, 1, TokenKind::Bracket});
            ++i;
        } else if (c == ',' || c == '=' || c == '.') {
            tokens.push_back({i, 1, TokenKind::Punctuation});
            ++i;
        } else {
            // A key inside an inline table, or a scalar.
            const qsizetype key = keyEnd(line, i);
            if (key > i) {
                qsizetype after = key;
                while (after < line.size() && isBlank(line[after]))
                    ++after;
                if (after < line.size() && line[after] == '=' && classify(line.sliced(i, key - i)) != Scalar::Float) {
                    keyTokens(line, i, key, tokens);
                    i = key;
                    continue;
                }
            }
            const qsizetype end = std::max(scalarEnd(line, i), i + 1);
            tokens.push_back({i, end - i, scalarKind(line.sliced(i, end - i))});
            i = end;
        }
    }
}

// [table] or [[array of tables]] on its own line (not "[1, 2]" in a multi-line array).
bool isHeader(QByteArrayView line, qsizetype start)
{
    static const QRegularExpression header(QStringLiteral(
        "^\\[\\[?[ \\t]*(?:[A-Za-z0-9_-]+|\"[^\"\\n]*\"|'[^'\\n]*')(?:[ \\t]*\\.[ \\t]*(?:[A-Za-z0-9_-]+|\"[^\"\\n]*\"|'[^'\\n]*'))*[ \\t]*\\]\\]?[ \\t]*(?:#.*)?\\r?$"));
    return header.match(QString::fromUtf8(line.sliced(start).toByteArray())).hasMatch();
}

// ---- The reader

class Parser
{
public:
    Parser(QByteArrayView text, const std::atomic_bool *cancelled, StructureTree *tree, DataValue *root, QStringList *notes)
        : m_text(text), m_cancelled(cancelled), m_tree(tree), m_root(root), m_notes(notes)
    {
        if (m_root)
            *m_root = DataValue::object();
    }

    bool run(QString *firstError)
    {
        while (m_pos < m_text.size() && !failed()) {
            if (m_cancelled && m_cancelled->load(std::memory_order_relaxed))
                return false;
            skipBlanks();
            if (atLineEnd()) {
                skipLineEnd();
                continue;
            }
            if (m_text[m_pos] == '[')
                table();
            else
                keyValue(m_section, m_tablePath, true);
            endOfLine();
        }
        if (failed() && firstError)
            *firstError = m_firstError;
        return !failed();
    }

private:
    enum class Def : quint8 { Value, Closed, Table, Implicit, Dotted, ArrayOfTables };

    struct Key
    {
        QStringList parts;
        qsizetype start = 0;
        qsizetype end = 0;
    };

    QByteArrayView m_text;
    qsizetype m_pos = 0;
    const std::atomic_bool *m_cancelled;
    StructureTree *m_tree;
    DataValue *m_root;
    QStringList *m_notes;
    QString m_firstError;
    bool m_failed = false;

    int m_section = -1;          // the node of the current table
    QStringList m_tablePath;     // its path ("#n": the element of an array of tables)
    QHash<QString, Def> m_defs;  // what each path is
    QHash<QString, int> m_arrays; // elements of each array of tables
    int m_sections = 0;
    int m_inlineTables = 0;

    bool failed() const { return m_failed; }

    void error(qsizetype offset, qsizetype length, const QString &text, SyntaxError::Severity severity = SyntaxError::Severity::Error)
    {
        if (m_tree) {
            if (m_tree->errors.size() < kMaxErrors)
                m_tree->errors.push_back({offset, length, text, severity});
            return;
        }
        if (m_failed)
            return;
        const qsizetype line = m_text.first(std::min(offset, m_text.size())).count('\n') + 1;
        m_firstError = message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Line %1: %2")).arg(line).arg(text);
        m_failed = true;
    }

    void note(const QString &text)
    {
        if (m_notes && !m_notes->contains(text))
            m_notes->append(text);
    }

    static QString joined(const QStringList &path) { return path.join(QChar(0x1F)); }

    static QString shown(const QStringList &path)
    {
        QStringList parts;
        for (const QString &part : path)
            if (!part.startsWith(QChar(0x1E)))
                parts << (isBareKey(part) ? part : QLatin1Char('"') + part + QLatin1Char('"'));
        return parts.join(QLatin1Char('.'));
    }

    // ---- characters

    void skipBlanks()
    {
        while (m_pos < m_text.size() && isBlank(m_text[m_pos]))
            ++m_pos;
    }
    bool atLineEnd() const
    {
        return m_pos >= m_text.size() || m_text[m_pos] == '\n' || m_text[m_pos] == '#'
               || (m_text[m_pos] == '\r' && m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '\n');
    }
    void skipLineEnd()
    {
        if (m_pos < m_text.size() && m_text[m_pos] == '#')
            while (m_pos < m_text.size() && m_text[m_pos] != '\n')
                ++m_pos;
        if (m_pos < m_text.size() && m_text[m_pos] == '\r')
            ++m_pos;
        if (m_pos < m_text.size() && m_text[m_pos] == '\n')
            ++m_pos;
    }
    qsizetype lineEnd(qsizetype from) const
    {
        qsizetype end = m_text.indexOf('\n', from);
        if (end < 0)
            end = m_text.size();
        if (end > from && m_text[end - 1] == '\r')
            --end;
        return end;
    }
    // After a statement: blanks, maybe a comment, the line end.
    void endOfLine()
    {
        skipBlanks();
        if (!atLineEnd()) {
            const qsizetype end = lineEnd(m_pos);
            error(m_pos, end - m_pos, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Expected the end of the line")));
            m_pos = end;
        }
        skipLineEnd();
    }
    // Inside arrays: blanks, line ends and comments.
    void skipSpace()
    {
        for (;;) {
            skipBlanks();
            if (m_pos >= m_text.size())
                return;
            if (m_text[m_pos] == '#' || m_text[m_pos] == '\n' || m_text[m_pos] == '\r') {
                const qsizetype before = m_pos;
                skipLineEnd();
                if (m_pos == before)
                    ++m_pos; // a lone \r
                continue;
            }
            return;
        }
    }

    // ---- keys

    std::optional<Key> key()
    {
        Key key;
        key.start = m_pos;
        for (;;) {
            skipBlanks();
            if (m_pos >= m_text.size())
                break;
            const char c = m_text[m_pos];
            if (c == '"' || c == '\'') {
                const qsizetype start = m_pos;
                bool closed = false;
                const qsizetype end = stringEnd(m_text, m_pos, closed);
                if (!closed) {
                    error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The quote is not closed")));
                    m_pos = end;
                    return std::nullopt;
                }
                key.parts << (c == '"' ? unescape(start + 1, end - 1) : QString::fromUtf8(m_text.sliced(start + 1, end - start - 2)));
                m_pos = end;
            } else if (isBareChar(c)) {
                const qsizetype start = m_pos;
                while (m_pos < m_text.size() && isBareChar(m_text[m_pos]))
                    ++m_pos;
                key.parts << QString::fromLatin1(m_text.sliced(start, m_pos - start));
            } else {
                break;
            }
            key.end = m_pos;
            skipBlanks();
            if (m_pos < m_text.size() && m_text[m_pos] == '.') {
                ++m_pos;
                continue;
            }
            return key;
        }
        error(m_pos, 0, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "A key is missing")));
        return std::nullopt;
    }

    // ---- data

    DataValue *member(DataValue *object, const QString &name, DataValue::Kind kind)
    {
        for (auto &[key, value] : object->members)
            if (key == name)
                return &value;
        object->members.emplace_back(name, kind == DataValue::Kind::Array ? DataValue::array() : DataValue::object());
        return &object->members.back().second;
    }
    DataValue *walk(const QStringList &path)
    {
        DataValue *value = m_root;
        for (const QString &part : path) {
            if (part.startsWith(QChar(0x1E))) {
                const int index = part.mid(1).toInt();
                if (value->kind != DataValue::Kind::Array || index >= int(value->items.size()))
                    return nullptr;
                value = &value->items[size_t(index)];
            } else {
                if (value->kind != DataValue::Kind::Object)
                    return nullptr;
                value = member(value, part, DataValue::Kind::Object);
            }
        }
        return value;
    }

    // ---- tables

    void table()
    {
        const qsizetype start = m_pos;
        const bool array = m_text.sliced(m_pos).startsWith("[[");
        m_pos += array ? 2 : 1;
        skipBlanks();
        const qsizetype nameStart = m_pos;
        const std::optional<Key> name = key();
        if (!name) {
            m_pos = lineEnd(m_pos);
            return;
        }
        const qsizetype nameEnd = name->end;
        skipBlanks();
        if (!m_text.sliced(m_pos).startsWith(array ? "]]" : "]"))
            error(m_pos, 0, array ? message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Missing ]]"))
                                  : message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Missing ]")));
        else
            m_pos += array ? 2 : 1;

        // The path: earlier parts may be tables or arrays of tables (their last element).
        QStringList path;
        bool ok = true;
        for (qsizetype i = 0; i < name->parts.size() && ok; ++i) {
            path << name->parts[i];
            const QString id = joined(path);
            const auto def = m_defs.constFind(id);
            const bool last = i == name->parts.size() - 1;
            if (!last) {
                if (def == m_defs.cend()) {
                    m_defs.insert(id, Def::Implicit);
                } else if (*def == Def::ArrayOfTables) {
                    path << QChar(0x1E) + QString::number(m_arrays.value(id) - 1);
                } else if (*def == Def::Value || *def == Def::Closed) {
                    error(nameStart, nameEnd - nameStart, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "%1 is already a value")).arg(shown(path)));
                    ok = false;
                }
                continue;
            }
            if (array) {
                if (def == m_defs.cend() || *def == Def::ArrayOfTables) {
                    m_defs.insert(id, Def::ArrayOfTables);
                    const int index = m_arrays.value(id);
                    m_arrays.insert(id, index + 1);
                    if (m_root) {
                        QStringList parent = path;
                        parent.removeLast();
                        if (DataValue *owner = walk(parent)) {
                            DataValue *list = member(owner, path.last(), DataValue::Kind::Array);
                            list->items.push_back(DataValue::object());
                        }
                    }
                    path << QChar(0x1E) + QString::number(index);
                } else {
                    error(nameStart, nameEnd - nameStart,
                          message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "%1 is already defined and no array of tables")).arg(shown(path)));
                    ok = false;
                }
            } else if (def == m_defs.cend() || *def == Def::Implicit) {
                m_defs.insert(id, Def::Table);
                if (m_root)
                    walk(path);
            } else {
                error(nameStart, nameEnd - nameStart,
                      *def == Def::Table ? message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The table [%1] is defined twice")).arg(shown(path))
                                         : message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "%1 is already defined")).arg(shown(path)));
                ok = false;
            }
        }
        m_tablePath = ok ? path : QStringList{QStringLiteral("\x1D")}; // after an error: a place of its own
        if (m_tree) {
            StructureNode node;
            node.kind = StructureNode::Kind::Section;
            node.start = start;
            node.end = m_pos;
            node.index = m_sections++;
            node.nameStart = nameStart;
            node.nameLength = int(nameEnd - nameStart);
            m_tree->nodes.push_back(node);
            m_section = int(m_tree->nodes.size()) - 1;
        }
    }

    // ---- key = value; in a table (top level) or an inline table

    void keyValue(int parent, const QStringList &table, bool topLevel)
    {
        const qsizetype start = m_pos;
        const std::optional<Key> name = key();
        if (!name) {
            if (topLevel) {
                const qsizetype end = lineEnd(m_pos);
                if (end > start)
                    error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Expected key = value")));
                m_pos = end;
            }
            return;
        }
        skipBlanks();
        if (m_pos >= m_text.size() || m_text[m_pos] != '=') {
            error(m_pos, 0, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Expected =")));
            if (topLevel)
                m_pos = lineEnd(m_pos);
            return;
        }
        ++m_pos;
        skipBlanks();

        // The path of the key, dotted parts make tables.
        QStringList path = table;
        bool ok = !table.startsWith(QStringLiteral("\x1D"));
        for (qsizetype i = 0; i < name->parts.size() && ok; ++i) {
            path << name->parts[i];
            const QString id = joined(path);
            const auto def = m_defs.constFind(id);
            if (i < name->parts.size() - 1) {
                if (def == m_defs.cend())
                    m_defs.insert(id, Def::Dotted);
                else if (*def != Def::Dotted && *def != Def::Implicit) {
                    error(name->start, name->end - name->start, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "%1 is already defined")).arg(shown(path)));
                    ok = false;
                }
            } else if (def != m_defs.cend()) {
                error(name->start, name->end - name->start, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Duplicate key %1")).arg(shown(path)));
                ok = false;
            }
        }

        int node = -1;
        if (m_tree) {
            StructureNode n;
            n.parent = parent;
            n.depth = parent >= 0 ? m_tree->nodes[size_t(parent)].depth + 1 : 0;
            n.nameStart = name->start;
            n.nameLength = int(name->end - name->start);
            n.start = m_pos;
            if (parent >= 0)
                n.index = m_tree->nodes[size_t(parent)].childCount++;
            m_tree->nodes.push_back(n);
            node = int(m_tree->nodes.size()) - 1;
        }
        DataValue data;
        const bool closed = value(node, m_root ? &data : nullptr);
        if (ok) {
            m_defs.insert(joined(path), closed ? Def::Closed : Def::Value);
            if (m_root) {
                QStringList owner = path;
                owner.removeLast();
                if (DataValue *object = walk(owner); object && object->kind == DataValue::Kind::Object)
                    object->members.emplace_back(path.last(), std::move(data));
            }
        }
        if (m_tree && parent >= 0 && m_tree->nodes[size_t(parent)].kind == StructureNode::Kind::Section)
            m_tree->nodes[size_t(parent)].end = std::max(m_tree->nodes[size_t(parent)].end, qint64(m_pos));
    }

    // A value at m_pos; `node` is its tree node (its kind and end are set here). Returns true for
    // arrays and inline tables (they cannot be extended later).
    bool value(int node, DataValue *data)
    {
        const qsizetype start = m_pos;
        const auto finish = [&](StructureNode::Kind kind) {
            if (node >= 0) {
                m_tree->nodes[size_t(node)].kind = kind;
                m_tree->nodes[size_t(node)].end = m_pos;
            }
        };
        if (m_pos >= m_text.size() || atLineEnd()) {
            error(m_pos, 0, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "A value is missing")));
            finish(StructureNode::Kind::Scalar);
            return false;
        }
        const char c = m_text[m_pos];
        if (c == '[') {
            array(node, data);
            return true;
        }
        if (c == '{') {
            inlineTable(node, data);
            return true;
        }
        if (c == '"' || c == '\'') {
            const QString text = string();
            if (data)
                *data = DataValue::string(text);
            finish(StructureNode::Kind::Scalar);
            return false;
        }
        const qsizetype end = scalarEnd(m_text, m_pos);
        const QByteArrayView token = m_text.sliced(start, end - start);
        m_pos = end;
        finish(StructureNode::Kind::Scalar);
        const Scalar kind = token.isEmpty() ? Scalar::Invalid : classify(token);
        if (kind == Scalar::Invalid) {
            error(start, std::max<qsizetype>(end - start, 1), message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Invalid value")));
            if (token.isEmpty() && m_pos < m_text.size())
                ++m_pos;
            return false;
        }
        if (!data)
            return false;
        QByteArray plain = token.toByteArray();
        plain.replace('_', QByteArray());
        switch (kind) {
        case Scalar::Bool:
            *data = DataValue::boolean(plain == "true");
            break;
        case Scalar::Integer:
            if (plain.startsWith('+'))
                plain.remove(0, 1);
            if (plain.size() > 2 && plain[0] == '0' && (plain[1] == 'x' || plain[1] == 'o' || plain[1] == 'b')) {
                const int base = plain[1] == 'x' ? 16 : plain[1] == 'o' ? 8 : 2;
                plain = QByteArray::number(plain.mid(2).toULongLong(nullptr, base));
            }
            *data = DataValue::number(QString::fromLatin1(plain));
            break;
        case Scalar::Float:
            if (plain.startsWith('+'))
                plain.remove(0, 1);
            *data = isJsonNumber(QString::fromLatin1(plain)) ? DataValue::number(QString::fromLatin1(plain))
                                                             : DataValue::string(QString::fromLatin1(plain));
            break;
        case Scalar::Special:
            *data = DataValue::string(QString::fromLatin1(plain));
            note(message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "inf and nan became text.")));
            break;
        case Scalar::DateTime:
            *data = DataValue::string(QString::fromLatin1(token.toByteArray()));
            note(message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Dates and times became text.")));
            break;
        case Scalar::Invalid: break;
        }
        return false;
    }

    void array(int node, DataValue *data)
    {
        const qsizetype open = m_pos;
        ++m_pos;
        if (data)
            *data = DataValue::array();
        int index = 0;
        bool closed = false;
        while (!failed()) {
            skipSpace();
            if (m_pos >= m_text.size())
                break;
            if (m_text[m_pos] == ']') {
                ++m_pos;
                closed = true;
                break;
            }
            int child = -1;
            if (m_tree) {
                StructureNode n;
                n.parent = node;
                n.depth = node >= 0 ? m_tree->nodes[size_t(node)].depth + 1 : 0;
                n.start = m_pos;
                n.index = index;
                m_tree->nodes.push_back(n);
                child = int(m_tree->nodes.size()) - 1;
                if (node >= 0)
                    ++m_tree->nodes[size_t(node)].childCount;
            }
            ++index;
            DataValue item;
            const qsizetype before = m_pos;
            value(child, data ? &item : nullptr);
            if (data)
                data->items.push_back(std::move(item));
            skipSpace();
            if (m_pos < m_text.size() && m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_text.size() && m_text[m_pos] == ']')
                continue;
            error(m_pos, 0, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Expected , or ]")));
            if (m_pos == before)
                ++m_pos;
            break;
        }
        if (!closed)
            error(open, 1, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The array is not closed")));
        if (node >= 0) {
            StructureNode &n = m_tree->nodes[size_t(node)];
            n.kind = StructureNode::Kind::Array;
            n.end = m_pos;
            n.closed = closed;
        }
    }

    void inlineTable(int node, DataValue *data)
    {
        const qsizetype open = m_pos;
        ++m_pos;
        if (data)
            *data = DataValue::object();
        if (node >= 0)
            m_tree->nodes[size_t(node)].kind = StructureNode::Kind::Object;
        // Its keys live in a table of their own (paths below a private name).
        const QStringList table{QStringLiteral("\x1C") + QString::number(++m_inlineTables)};
        DataValue *saved = m_root;
        DataValue local = DataValue::object();
        if (data) {
            local.members.emplace_back(table.first(), DataValue::object());
            m_root = &local;
        }
        bool closed = false;
        while (!failed()) {
            skipSpace(); // TOML 1.1 allows line breaks
            if (m_pos >= m_text.size())
                break;
            if (m_text[m_pos] == '}') {
                ++m_pos;
                closed = true;
                break;
            }
            const qsizetype before = m_pos;
            keyValue(node, table, false);
            skipSpace();
            if (m_pos < m_text.size() && m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_text.size() && m_text[m_pos] == '}')
                continue;
            error(m_pos, 0, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Expected , or }")));
            if (m_pos == before || (m_pos < m_text.size() && m_text[m_pos] != '\n'))
                m_pos = lineEnd(m_pos);
            break;
        }
        if (data) {
            m_root = saved;
            *data = std::move(local.members.front().second);
        }
        if (!closed)
            error(open, 1, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The inline table is not closed")));
        if (node >= 0) {
            StructureNode &n = m_tree->nodes[size_t(node)];
            n.end = m_pos;
            n.closed = closed;
        }
    }

    // ---- strings

    QString string()
    {
        const qsizetype start = m_pos;
        const char quote = m_text[m_pos];
        const QByteArray fence(3, quote);
        if (m_text.sliced(m_pos).startsWith(fence)) {
            qsizetype close = m_text.indexOf(fence, m_pos + 3);
            if (close < 0) {
                error(start, 3, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The string is not closed")));
                m_pos = m_text.size();
                return {};
            }
            for (int extra = 0; extra < 2 && close + 3 < m_text.size() && m_text[close + 3] == quote; ++extra)
                ++close; // up to two quotes may stand before the closing ones
            qsizetype contentStart = m_pos + 3;
            if (m_text.sliced(contentStart).startsWith("\r\n"))
                contentStart += 2;
            else if (m_text.sliced(contentStart).startsWith("\n"))
                contentStart += 1;
            m_pos = close + 3;
            if (m_tree && m_text.sliced(start, m_pos - start).contains('\n'))
                m_tree->ranges.push_back({start, m_pos, TokenKind::String});
            if (quote == '\'')
                return QString::fromUtf8(m_text.sliced(contentStart, close - contentStart)).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            return unescape(contentStart, close, true);
        }
        bool closed = false;
        const qsizetype end = stringEnd(m_text, m_pos, closed);
        m_pos = end;
        if (!closed) {
            error(start, end - start, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "The string is not closed")));
            return {};
        }
        if (quote == '\'')
            return QString::fromUtf8(m_text.sliced(start + 1, end - start - 2));
        return unescape(start + 1, end - 1);
    }

    // The text of a basic string between `from` and `to`, escapes resolved.
    QString unescape(qsizetype from, qsizetype to, bool multiLine = false)
    {
        QByteArray out;
        for (qsizetype i = from; i < to; ++i) {
            const char c = m_text[i];
            if (c != '\\') {
                if (!(multiLine && c == '\r' && i + 1 < to && m_text[i + 1] == '\n'))
                    out += c;
                continue;
            }
            if (++i >= to)
                break;
            const char e = m_text[i];
            switch (e) {
            case 'b': out += '\b'; break;
            case 't': out += '\t'; break;
            case 'n': out += '\n'; break;
            case 'f': out += '\f'; break;
            case 'r': out += '\r'; break;
            case 'e': out += '\x1B'; break;
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case 'x':
            case 'u':
            case 'U': {
                const int digits = e == 'x' ? 2 : e == 'u' ? 4 : 8;
                bool ok = i + digits < to + 1;
                const uint code = ok ? m_text.sliced(i + 1, std::min<qsizetype>(digits, to - i - 1)).toByteArray().toUInt(&ok, 16) : 0;
                if (!ok || i + digits >= to + 1 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
                    error(i - 1, 2, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Invalid escape")));
                    break;
                }
                const char32_t character = code;
                out += QString::fromUcs4(&character, 1).toUtf8();
                i += digits;
                break;
            }
            default:
                if (multiLine && (isBlank(e) || e == '\r' || e == '\n')) {
                    // A backslash at the line end: the line break and the blanks after it go.
                    qsizetype j = i;
                    while (j < to && (isBlank(m_text[j]) || m_text[j] == '\r' || m_text[j] == '\n'))
                        ++j;
                    if (m_text.sliced(i, j - i).contains('\n')) {
                        i = j - 1;
                        break;
                    }
                }
                error(i - 1, 2, message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Invalid escape")));
                break;
            }
        }
        return QString::fromUtf8(out);
    }
};

} // namespace

bool isBareKey(QStringView key)
{
    if (key.isEmpty())
        return false;
    for (const QChar c : key)
        if (c.unicode() > 0x7F || !isBareChar(char(c.unicode())))
            return false;
    return true;
}

bool parse(QByteArrayView text, const std::atomic_bool *cancelled, StructureTree *tree, DataValue *root, QStringList *notes,
           QString *firstError)
{
    Parser parser(text, cancelled, tree, root, notes);
    const bool ok = parser.run(firstError);
    if (tree) {
        std::stable_sort(tree->errors.begin(), tree->errors.end(), [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        std::sort(tree->ranges.begin(), tree->ranges.end(), [](const StyledRange &a, const StyledRange &b) { return a.start < b.start; });
    }
    return ok;
}

void highlightLine(QByteArrayView line, std::vector<Token> &tokens)
{
    qsizetype i = 0;
    while (i < line.size() && isBlank(line[i]))
        ++i;
    if (i >= line.size())
        return;
    if (line[i] == '[' && isHeader(line, i)) {
        const bool array = line.sliced(i).startsWith("[[");
        tokens.push_back({i, array ? 2 : 1, TokenKind::Bracket});
        const qsizetype nameStart = i + (array ? 2 : 1);
        // The name: keys colored as the section, dots as punctuation.
        qsizetype j = nameStart;
        while (j < line.size() && isBlank(line[j]))
            ++j;
        const qsizetype end = keyEnd(line, j);
        std::vector<Token> parts;
        keyTokens(line, j, end, parts);
        for (Token &t : parts) {
            if (t.kind == TokenKind::Key)
                t.kind = TokenKind::Section;
            tokens.push_back(t);
        }
        const qsizetype bracket = line.indexOf(array ? "]]" : "]", end);
        if (bracket >= 0) {
            tokens.push_back({bracket, array ? 2 : 1, TokenKind::Bracket});
            valueTokens(line, bracket + (array ? 2 : 1), tokens); // a comment after it
        }
        return;
    }
    const qsizetype key = keyEnd(line, i);
    if (key > i) {
        qsizetype after = key;
        while (after < line.size() && isBlank(line[after]))
            ++after;
        if (after < line.size() && line[after] == '=') {
            keyTokens(line, i, key, tokens);
            tokens.push_back({after, 1, TokenKind::Punctuation});
            valueTokens(line, after + 1, tokens);
            return;
        }
    }
    valueTokens(line, i, tokens); // a line of a multi-line array or inline table
}

} // namespace wplus::toml
