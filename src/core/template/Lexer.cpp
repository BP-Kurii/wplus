#include "core/template/Lexer.h"

#include <QSet>

#include <limits>

namespace wplus::bt {

namespace {

constexpr int kMaxIncludeDepth = 32;
constexpr int kMaxExpansionDepth = 64;

bool isIdentStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentChar(char c)
{
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

int hexValue(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// A line of a file: a token or a directive ("#include ..." with the rest of its line).
struct Raw
{
    Token token;
    bool directive = false;
    QByteArray rest; // directives: the text after '#', continuation lines joined
};

class Scanner
{
public:
    Scanner(const QByteArray &text, int file, int line = 1)
        : m_text(text)
        , m_file(file)
        , m_line(line)
    {
    }

    // The next token or directive; false at the end.
    bool next(Raw *raw)
    {
        skipSpace();
        if (m_pos >= m_text.size())
            return false;
        raw->directive = false;
        raw->token = Token();
        raw->token.place = {m_file, m_line};
        const char c = m_text[m_pos];
        if (c == '#' && m_lineStart && m_directives) {
            ++m_pos;
            raw->directive = true;
            raw->rest = logicalLine();
            m_lineStart = true;
            return true;
        }
        m_lineStart = false;
        token(&raw->token);
        return true;
    }

    void setDirectives(bool on) { m_directives = on; }

private:
    [[noreturn]] void fail(const QString &message) const { throw SyntaxError{message, {m_file, m_line}}; }

    char at(qsizetype k) const { return k < m_text.size() ? m_text[k] : '\0'; }

    void skipSpace()
    {
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if (c == '\n') {
                ++m_line;
                ++m_pos;
                m_lineStart = true;
            } else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
                ++m_pos;
            } else if (c == '\\' && (at(m_pos + 1) == '\n' || (at(m_pos + 1) == '\r' && at(m_pos + 2) == '\n'))) {
                m_pos += at(m_pos + 1) == '\n' ? 2 : 3;
                ++m_line;
            } else if (c == '/' && at(m_pos + 1) == '/') {
                while (m_pos < m_text.size() && m_text[m_pos] != '\n')
                    ++m_pos;
            } else if (c == '/' && at(m_pos + 1) == '*') {
                const int startLine = m_line;
                m_pos += 2;
                while (m_pos < m_text.size() && !(m_text[m_pos] == '*' && at(m_pos + 1) == '/')) {
                    if (m_text[m_pos] == '\n')
                        ++m_line;
                    ++m_pos;
                }
                if (m_pos >= m_text.size())
                    throw SyntaxError{QStringLiteral("The comment is not closed (*/ is missing)."), {m_file, startLine}};
                m_pos += 2;
            } else {
                break;
            }
        }
    }

    // The rest of the line (continuations joined, // comments dropped, /* */ kept for the
    // directive's own scanner), the position after its newline.
    QByteArray logicalLine()
    {
        QByteArray line;
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if (c == '\\' && (at(m_pos + 1) == '\n' || (at(m_pos + 1) == '\r' && at(m_pos + 2) == '\n'))) {
                m_pos += at(m_pos + 1) == '\n' ? 2 : 3;
                ++m_line;
                line += ' ';
                continue;
            }
            if (c == '\n')
                break;
            if (c == '/' && at(m_pos + 1) == '/') {
                while (m_pos < m_text.size() && m_text[m_pos] != '\n')
                    ++m_pos;
                break;
            }
            if (c == '/' && at(m_pos + 1) == '*') { // a comment inside the directive: may span lines
                m_pos += 2;
                while (m_pos < m_text.size() && !(m_text[m_pos] == '*' && at(m_pos + 1) == '/')) {
                    if (m_text[m_pos] == '\n')
                        ++m_line;
                    ++m_pos;
                }
                m_pos += 2;
                line += ' ';
                continue;
            }
            if (c == '"' || c == '\'') { // keep literals whole ("//" inside a string)
                const char quote = c;
                line += c;
                ++m_pos;
                while (m_pos < m_text.size() && m_text[m_pos] != quote && m_text[m_pos] != '\n') {
                    if (m_text[m_pos] == '\\' && m_pos + 1 < m_text.size()) {
                        line += m_text[m_pos];
                        ++m_pos;
                    }
                    line += m_text[m_pos];
                    ++m_pos;
                }
                if (m_pos < m_text.size() && m_text[m_pos] == quote) {
                    line += quote;
                    ++m_pos;
                }
                continue;
            }
            line += c;
            ++m_pos;
        }
        return line;
    }

    // One escape sequence after the backslash; the byte it stands for.
    int escape()
    {
        const char c = at(m_pos++);
        switch (c) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case 'a': return 7;
        case 'b': return 8;
        case 'f': return 12;
        case 'v': return 11;
        case 'e': return 27;
        case '\\': return '\\';
        case '\'': return '\'';
        case '"': return '"';
        case '?': return '?';
        case 'x': {
            int value = 0;
            int digits = 0;
            while (hexValue(at(m_pos)) >= 0 && digits < 2) {
                value = value * 16 + hexValue(at(m_pos++));
                ++digits;
            }
            if (digits == 0)
                fail(QStringLiteral("\\x needs hex digits."));
            return value;
        }
        default:
            if (c >= '0' && c <= '7') {
                int value = c - '0';
                for (int k = 0; k < 2 && at(m_pos) >= '0' && at(m_pos) <= '7'; ++k)
                    value = value * 8 + (at(m_pos++) - '0');
                return value & 0xFF;
            }
            return static_cast<unsigned char>(c);
        }
    }

    void token(Token *t)
    {
        const char c = m_text[m_pos];
        if (isIdentStart(c)) {
            const qsizetype start = m_pos;
            while (m_pos < m_text.size() && isIdentChar(m_text[m_pos]))
                ++m_pos;
            t->kind = Tok::Ident;
            t->text = m_text.mid(start, m_pos - start);
            // L"wide" and L'c': the prefix is dropped (strings are bytes here)
            if (t->text == "L" && (at(m_pos) == '"' || at(m_pos) == '\''))
                token(t);
            return;
        }
        if (isDigit(c) || (c == '.' && isDigit(at(m_pos + 1)))) {
            number(t);
            return;
        }
        if (c == '"') {
            ++m_pos;
            t->kind = Tok::String;
            while (true) {
                if (m_pos >= m_text.size() || m_text[m_pos] == '\n')
                    fail(QStringLiteral("The string is not closed (\" is missing)."));
                const char d = m_text[m_pos++];
                if (d == '"')
                    break;
                if (d == '\\')
                    t->text += char(escape());
                else
                    t->text += d;
            }
            return;
        }
        if (c == '\'') {
            ++m_pos;
            quint64 value = 0;
            int count = 0;
            while (true) {
                if (m_pos >= m_text.size() || m_text[m_pos] == '\n')
                    fail(QStringLiteral("The character is not closed (' is missing)."));
                const char d = m_text[m_pos++];
                if (d == '\'')
                    break;
                const int byte = d == '\\' ? escape() : static_cast<unsigned char>(d);
                value = (value << 8) | quint64(byte & 0xFF);
                ++count;
            }
            if (count == 0)
                fail(QStringLiteral("An empty character ('') is not allowed."));
            t->kind = Tok::Int;
            t->i = qint64(value);
            return;
        }
        static const char *const kPunct[] = {">>=", "<<=", "...", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=",
                                             "&&",  "||",  "+=",  "-=", "*=", "/=", "%=", "&=", "|=", "^=", "::", "##"};
        for (const char *p : kPunct) {
            const qsizetype n = qsizetype(qstrlen(p));
            if (m_text.mid(m_pos, n) == p) {
                t->kind = Tok::Punct;
                t->text = p;
                m_pos += n;
                return;
            }
        }
        if (QByteArrayView("{}[]();,.<>+-*/%&|^!~?:=#").contains(c)) {
            t->kind = Tok::Punct;
            t->text = QByteArray(1, c);
            ++m_pos;
            return;
        }
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F)
            fail(QStringLiteral("Unexpected byte 0x%1.").arg(static_cast<unsigned char>(c), 2, 16, QLatin1Char('0')));
        fail(QStringLiteral("Unexpected character '%1'.").arg(QLatin1Char(c)));
    }

    void number(Token *t)
    {
        const qsizetype start = m_pos;
        t->kind = Tok::Int;
        auto suffix = [&] {
            while (true) {
                const char s = at(m_pos);
                if (s == 'u' || s == 'U') {
                    t->isUnsigned = true;
                    ++m_pos;
                } else if (s == 'l' || s == 'L') {
                    ++m_pos;
                } else {
                    break;
                }
            }
            if (isIdentChar(at(m_pos)))
                fail(QStringLiteral("Not a number: %1").arg(QString::fromLatin1(m_text.mid(start, m_pos - start + 1))));
        };
        auto accumulate = [&](int base, int digit, quint64 *value) {
            const quint64 next = *value * quint64(base) + quint64(digit);
            if (*value > (std::numeric_limits<quint64>::max() - quint64(digit)) / quint64(base))
                fail(QStringLiteral("The number is too large."));
            *value = next;
        };
        quint64 value = 0;
        if (at(m_pos) == '0' && (at(m_pos + 1) == 'x' || at(m_pos + 1) == 'X')) {
            m_pos += 2;
            if (hexValue(at(m_pos)) < 0)
                fail(QStringLiteral("0x needs hex digits."));
            while (hexValue(at(m_pos)) >= 0 || at(m_pos) == '\'')
                if (at(m_pos) == '\'')
                    ++m_pos;
                else
                    accumulate(16, hexValue(at(m_pos++)), &value);
            suffix();
        } else if (at(m_pos) == '0' && (at(m_pos + 1) == 'b' || at(m_pos + 1) == 'B')) {
            m_pos += 2;
            while (at(m_pos) == '0' || at(m_pos) == '1')
                accumulate(2, at(m_pos++) - '0', &value);
            suffix();
        } else {
            while (isDigit(at(m_pos)))
                ++m_pos;
            bool isFloat = false;
            if (at(m_pos) == '.' && at(m_pos + 1) != '.') {
                isFloat = true;
                ++m_pos;
                while (isDigit(at(m_pos)))
                    ++m_pos;
            }
            if ((at(m_pos) == 'e' || at(m_pos) == 'E')
                && (isDigit(at(m_pos + 1)) || ((at(m_pos + 1) == '+' || at(m_pos + 1) == '-') && isDigit(at(m_pos + 2))))) {
                isFloat = true;
                m_pos += 2;
                while (isDigit(at(m_pos)))
                    ++m_pos;
            }
            const QByteArray digits = m_text.mid(start, m_pos - start);
            if (isFloat) {
                t->kind = Tok::Float;
                t->f = digits.toDouble();
                if (at(m_pos) == 'f' || at(m_pos) == 'F' || at(m_pos) == 'l' || at(m_pos) == 'L')
                    ++m_pos;
                if (isIdentChar(at(m_pos)))
                    fail(QStringLiteral("Not a number: %1").arg(QString::fromLatin1(digits)));
                return;
            }
            const bool octal = digits.size() > 1 && digits[0] == '0';
            for (const char d : digits) {
                if (octal && d > '7')
                    fail(QStringLiteral("Not an octal number: %1").arg(QString::fromLatin1(digits)));
                accumulate(octal ? 8 : 10, d - '0', &value);
            }
            suffix();
        }
        if (value > quint64(std::numeric_limits<qint64>::max()))
            t->isUnsigned = true;
        t->i = qint64(value);
    }

    QByteArray m_text;
    qsizetype m_pos = 0;
    int m_file;
    int m_line;
    bool m_lineStart = true;
    bool m_directives = true;
};

std::vector<Token> scanLine(const QByteArray &text, Place place)
{
    Scanner scanner(text, place.file, place.line);
    scanner.setDirectives(false);
    std::vector<Token> tokens;
    Raw raw;
    while (scanner.next(&raw))
        tokens.push_back(raw.token);
    return tokens;
}

struct Macro
{
    bool function = false;
    bool variadic = false;
    std::vector<QByteArray> params;
    std::vector<Token> body;
};

class Preprocessor
{
public:
    Preprocessor(const IncludeFn &include, QStringList *files)
        : m_include(include)
        , m_files(files)
    {
    }

    std::vector<Token> run(const QString &source, const QString &fileName)
    {
        m_files->append(fileName);
        file(source.toUtf8(), 0, 0);
        Token end;
        end.kind = Tok::End;
        end.place = m_out.empty() ? Place{0, 1} : m_out.back().place;
        m_out.push_back(end);
        return std::move(m_out);
    }

private:
    struct Cond
    {
        bool active;  // tokens here are used
        bool taken;   // a branch of this #if was used
        bool outer;   // the #if itself is in an active part
        bool hadElse;
        Place place;
    };

    bool active() const { return m_conds.empty() || m_conds.back().active; }

    void file(const QByteArray &text, int fileIndex, int depth)
    {
        Scanner scanner(text, fileIndex);
        std::vector<Token> segment;
        const size_t condBase = m_conds.size();
        Raw raw;
        while (scanner.next(&raw)) {
            if (!raw.directive) {
                if (active())
                    segment.push_back(raw.token);
                continue;
            }
            if (!segment.empty()) {
                expand(segment, {}, &m_out, 0);
                segment.clear();
            }
            directive(raw, fileIndex, depth);
        }
        if (!segment.empty())
            expand(segment, {}, &m_out, 0);
        if (m_conds.size() > condBase)
            throw SyntaxError{QStringLiteral("#endif is missing."), m_conds.back().place};
    }

    void directive(const Raw &raw, int fileIndex, int depth)
    {
        const Place place = raw.token.place;
        std::vector<Token> line = scanLine(raw.rest, place);
        if (line.empty())
            return; // a lone '#'
        const QByteArray name = line.front().text;
        line.erase(line.begin());
        auto fail = [&](const QString &message) { throw SyntaxError{message, place}; };

        if (name == "if" || name == "ifdef" || name == "ifndef") {
            const bool outer = active();
            bool value = false;
            if (outer) {
                if (name == "if") {
                    value = condition(line, place);
                } else {
                    if (line.empty() || line.front().kind != Tok::Ident)
                        fail(QStringLiteral("#%1 needs a name.").arg(QString::fromLatin1(name)));
                    value = m_macros.contains(line.front().text) == (name == "ifdef");
                }
            }
            m_conds.push_back({outer && value, outer && value, outer, false, place});
            return;
        }
        if (name == "elif") {
            if (m_conds.empty() || m_conds.back().hadElse)
                fail(QStringLiteral("#elif without #if."));
            Cond &cond = m_conds.back();
            const bool value = cond.outer && !cond.taken && condition(line, place);
            cond.active = value;
            cond.taken = cond.taken || value;
            return;
        }
        if (name == "else") {
            if (m_conds.empty() || m_conds.back().hadElse)
                fail(QStringLiteral("#else without #if."));
            Cond &cond = m_conds.back();
            cond.active = cond.outer && !cond.taken;
            cond.taken = true;
            cond.hadElse = true;
            return;
        }
        if (name == "endif") {
            if (m_conds.empty())
                fail(QStringLiteral("#endif without #if."));
            m_conds.pop_back();
            return;
        }
        if (!active())
            return;

        if (name == "define") {
            if (line.empty() || line.front().kind != Tok::Ident)
                fail(QStringLiteral("#define needs a name."));
            Macro macro;
            const QByteArray macroName = line.front().text;
            size_t k = 1;
            // A function-like macro: '(' right after the name, without a space.
            const qsizetype nameEnd = raw.rest.indexOf(macroName, raw.rest.indexOf("define") + 6) + macroName.size();
            if (line.size() > 1 && line[1].text == "(" && line[1].kind == Tok::Punct && nameEnd < raw.rest.size()
                && raw.rest[nameEnd] == '(') {
                macro.function = true;
                k = 2;
                while (k < line.size() && line[k].text != ")") {
                    if (line[k].text == "...")
                        macro.variadic = true;
                    else if (line[k].kind == Tok::Ident)
                        macro.params.push_back(line[k].text);
                    else if (line[k].text != ",")
                        fail(QStringLiteral("Unexpected '%1' in the parameters of #define.").arg(QString::fromLatin1(line[k].text)));
                    ++k;
                }
                if (k >= line.size())
                    fail(QStringLiteral("')' is missing in #define."));
                ++k;
            }
            macro.body.assign(line.begin() + qsizetype(k), line.end());
            m_macros.insert(macroName, std::move(macro));
            return;
        }
        if (name == "undef") {
            if (!line.empty())
                m_macros.remove(line.front().text);
            return;
        }
        if (name == "include") {
            const QByteArray rest = raw.rest.mid(raw.rest.indexOf("include") + 7).trimmed();
            QByteArray target;
            if (rest.startsWith('"') && rest.indexOf('"', 1) > 0)
                target = rest.mid(1, rest.indexOf('"', 1) - 1);
            else if (rest.startsWith('<') && rest.indexOf('>') > 0)
                target = rest.mid(1, rest.indexOf('>') - 1);
            else
                fail(QStringLiteral("#include needs \"file\" or <file>."));
            const QString includeName = QString::fromUtf8(target);
            if (m_once.contains(includeName))
                return;
            if (depth >= kMaxIncludeDepth)
                fail(QStringLiteral("#include goes deeper than %1 files.").arg(kMaxIncludeDepth));
            const std::optional<QString> text = m_include ? m_include(includeName, m_files->at(fileIndex)) : std::nullopt;
            if (!text)
                fail(QStringLiteral("The include file \"%1\" was not found.").arg(includeName));
            m_files->append(includeName);
            const int index = int(m_files->size()) - 1;
            const QString previous = m_currentInclude;
            m_currentInclude = includeName;
            file(text->toUtf8(), index, depth + 1);
            m_currentInclude = previous;
            return;
        }
        if (name == "pragma") {
            if (line.empty())
                return;
            if (line.front().text == "once") {
                if (!m_currentInclude.isEmpty())
                    m_once.insert(m_currentInclude);
                return;
            }
            if (line.front().text == "pack") {
                // pack(n), pack(push), pack(push, n), pack(pop), pack()
                std::vector<Token> args(line.begin() + 1, line.end());
                bool push = false;
                bool pop = false;
                std::optional<qint64> value;
                for (const Token &t : args) {
                    if (t.kind == Tok::Ident && t.text == "push")
                        push = true;
                    else if (t.kind == Tok::Ident && t.text == "pop")
                        pop = true;
                    else if (t.kind == Tok::Int)
                        value = t.i;
                }
                if (pop) {
                    m_pack = m_packStack.empty() ? 0 : m_packStack.back();
                    if (!m_packStack.empty())
                        m_packStack.pop_back();
                } else {
                    if (push)
                        m_packStack.push_back(m_pack);
                    if (value || !push)
                        m_pack = int(value.value_or(0));
                }
                Token t;
                t.kind = Tok::Pack;
                t.i = m_pack;
                t.place = place;
                m_out.push_back(t);
            }
            return; // displayname, ...: nothing to do
        }
        if (name == "error")
            fail(QStringLiteral("#error %1").arg(QString::fromUtf8(raw.rest.mid(raw.rest.indexOf("error") + 5).trimmed())));
        // #warning, #line, #link, #ident, ...: ignored
    }

    // Replaces macros in `in` (no directives) and appends the result to `out`.
    void expand(const std::vector<Token> &in, const QSet<QByteArray> &hidden, std::vector<Token> *out, int depth)
    {
        if (depth > kMaxExpansionDepth)
            throw SyntaxError{QStringLiteral("Macros expand too deeply."), in.empty() ? Place{} : in.front().place};
        for (size_t k = 0; k < in.size(); ++k) {
            const Token &t = in[k];
            const auto found = t.kind == Tok::Ident && !hidden.contains(t.text) ? m_macros.constFind(t.text) : m_macros.constEnd();
            if (found == m_macros.constEnd()) {
                out->push_back(t);
                continue;
            }
            const Macro &macro = *found;
            QSet<QByteArray> inner = hidden;
            inner.insert(t.text);
            if (!macro.function) {
                std::vector<Token> body = macro.body;
                for (Token &b : body)
                    b.place = t.place;
                expand(paste(body), inner, out, depth + 1);
                continue;
            }
            if (k + 1 >= in.size() || in[k + 1].kind != Tok::Punct || in[k + 1].text != "(") {
                out->push_back(t); // the name without a call
                continue;
            }
            // The arguments: split at top-level commas.
            std::vector<std::vector<Token>> args(1);
            int level = 0;
            size_t j = k + 2;
            for (; j < in.size(); ++j) {
                const Token &a = in[j];
                if (a.kind == Tok::Punct && (a.text == "(" || a.text == "[" || a.text == "{"))
                    ++level;
                if (a.kind == Tok::Punct && (a.text == ")" || a.text == "]" || a.text == "}")) {
                    if (level == 0 && a.text == ")")
                        break;
                    --level;
                }
                if (level == 0 && a.kind == Tok::Punct && a.text == ","
                    && !(macro.variadic && args.size() > macro.params.size())) {
                    args.emplace_back();
                    continue;
                }
                args.back().push_back(a);
            }
            if (j >= in.size())
                throw SyntaxError{QStringLiteral("')' is missing after the arguments of %1.").arg(QString::fromLatin1(t.text)), t.place};
            if (args.size() == 1 && args.front().empty() && macro.params.empty())
                args.clear();
            if (args.size() < macro.params.size() || (!macro.variadic && args.size() > macro.params.size()))
                throw SyntaxError{QStringLiteral("%1 needs %2 arguments.").arg(QString::fromLatin1(t.text)).arg(macro.params.size()), t.place};
            std::vector<Token> body;
            for (size_t b = 0; b < macro.body.size(); ++b) {
                const Token &bt = macro.body[b];
                // #param: the argument as a string
                if (bt.kind == Tok::Punct && bt.text == "#" && b + 1 < macro.body.size()) {
                    const int index = paramIndex(macro, macro.body[b + 1].text);
                    if (index >= 0) {
                        Token s;
                        s.kind = Tok::String;
                        s.place = t.place;
                        for (const Token &a : argument(macro, args, index)) {
                            if (!s.text.isEmpty())
                                s.text += ' ';
                            s.text += a.kind == Tok::Int ? QByteArray::number(a.i) : a.text;
                        }
                        body.push_back(s);
                        ++b;
                        continue;
                    }
                }
                const int index = bt.kind == Tok::Ident ? paramIndex(macro, bt.text) : -1;
                if (index < 0) {
                    Token copy = bt;
                    copy.place = t.place;
                    body.push_back(copy);
                    continue;
                }
                const bool pasted = (b + 1 < macro.body.size() && macro.body[b + 1].text == "##")
                    || (b > 0 && macro.body[b - 1].text == "##");
                std::vector<Token> arg = argument(macro, args, index);
                if (!pasted) {
                    std::vector<Token> expanded;
                    expand(arg, hidden, &expanded, depth + 1);
                    arg = std::move(expanded);
                }
                for (Token &a : arg)
                    a.place = t.place;
                body.insert(body.end(), arg.begin(), arg.end());
            }
            expand(paste(body), inner, out, depth + 1);
            k = j;
        }
    }

    static int paramIndex(const Macro &macro, const QByteArray &name)
    {
        for (size_t p = 0; p < macro.params.size(); ++p)
            if (macro.params[p] == name)
                return int(p);
        if (macro.variadic && name == "__VA_ARGS__")
            return int(macro.params.size());
        return -1;
    }

    static std::vector<Token> argument(const Macro &macro, const std::vector<std::vector<Token>> &args, int index)
    {
        if (macro.variadic && index == int(macro.params.size())) {
            std::vector<Token> rest;
            for (size_t a = macro.params.size(); a < args.size(); ++a) {
                if (a > macro.params.size()) {
                    Token comma;
                    comma.kind = Tok::Punct;
                    comma.text = ",";
                    rest.push_back(comma);
                }
                rest.insert(rest.end(), args[a].begin(), args[a].end());
            }
            return rest;
        }
        return size_t(index) < args.size() ? args[size_t(index)] : std::vector<Token>{};
    }

    // a ## b: the two tokens joined into one.
    static std::vector<Token> paste(const std::vector<Token> &in)
    {
        std::vector<Token> out;
        for (size_t k = 0; k < in.size(); ++k) {
            if (in[k].kind == Tok::Punct && in[k].text == "##" && !out.empty() && k + 1 < in.size()) {
                const Token &left = out.back();
                const Token &right = in[k + 1];
                const QByteArray text = (left.kind == Tok::Int ? QByteArray::number(left.i) : left.text)
                    + (right.kind == Tok::Int ? QByteArray::number(right.i) : right.text);
                std::vector<Token> joined = scanLine(text, left.place);
                out.pop_back();
                out.insert(out.end(), joined.begin(), joined.end());
                ++k;
                continue;
            }
            out.push_back(in[k]);
        }
        return out;
    }

    // #if: defined(), numbers, macros, ! && || == != < > <= >= + - * / % & | ^ ~ << >> ?: and ( ).
    bool condition(std::vector<Token> line, Place place)
    {
        std::vector<Token> resolved;
        for (size_t k = 0; k < line.size(); ++k) {
            if (line[k].kind == Tok::Ident && line[k].text == "defined") {
                QByteArray name;
                if (k + 1 < line.size() && line[k + 1].text == "(" && k + 3 < line.size()) {
                    name = line[k + 2].text;
                    k += 3;
                } else if (k + 1 < line.size()) {
                    name = line[k + 1].text;
                    k += 1;
                }
                Token t;
                t.kind = Tok::Int;
                t.i = m_macros.contains(name) ? 1 : 0;
                t.place = place;
                resolved.push_back(t);
                continue;
            }
            resolved.push_back(line[k]);
        }
        std::vector<Token> expanded;
        expand(resolved, {}, &expanded, 0);
        for (Token &t : expanded)
            if (t.kind == Tok::Ident) { // unknown names are 0, true is 1
                t.kind = Tok::Int;
                t.i = t.text == "true" ? 1 : 0;
            }
        size_t pos = 0;
        const qint64 value = conditional(expanded, pos, place);
        if (pos != expanded.size())
            throw SyntaxError{QStringLiteral("Cannot read the #if condition."), place};
        return value != 0;
    }

    static bool is(const std::vector<Token> &t, size_t pos, const char *punct)
    {
        return pos < t.size() && t[pos].kind == Tok::Punct && t[pos].text == punct;
    }

    qint64 conditional(const std::vector<Token> &t, size_t &pos, Place place)
    {
        const qint64 value = binary(t, pos, 0, place);
        if (is(t, pos, "?")) {
            ++pos;
            const qint64 a = conditional(t, pos, place);
            if (!is(t, pos, ":"))
                throw SyntaxError{QStringLiteral("':' is missing in the #if condition."), place};
            ++pos;
            const qint64 b = conditional(t, pos, place);
            return value ? a : b;
        }
        return value;
    }

    qint64 binary(const std::vector<Token> &t, size_t &pos, int level, Place place)
    {
        static const std::vector<std::vector<QByteArray>> kLevels = {
            {"||"}, {"&&"}, {"|"}, {"^"}, {"&"}, {"==", "!="}, {"<", ">", "<=", ">="}, {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
        if (level >= int(kLevels.size()))
            return unary(t, pos, place);
        qint64 left = binary(t, pos, level + 1, place);
        while (pos < t.size() && t[pos].kind == Tok::Punct) {
            const QByteArray op = t[pos].text;
            const auto &ops = kLevels[size_t(level)];
            if (std::find(ops.begin(), ops.end(), op) == ops.end())
                break;
            ++pos;
            const qint64 right = binary(t, pos, level + 1, place);
            if (op == "||") left = left || right;
            else if (op == "&&") left = left && right;
            else if (op == "|") left |= right;
            else if (op == "^") left ^= right;
            else if (op == "&") left &= right;
            else if (op == "==") left = left == right;
            else if (op == "!=") left = left != right;
            else if (op == "<") left = left < right;
            else if (op == ">") left = left > right;
            else if (op == "<=") left = left <= right;
            else if (op == ">=") left = left >= right;
            else if (op == "<<") left = right >= 0 && right < 64 ? qint64(quint64(left) << right) : 0;
            else if (op == ">>") left = right >= 0 && right < 64 ? left >> right : 0;
            else if (op == "+") left = qint64(quint64(left) + quint64(right));
            else if (op == "-") left = qint64(quint64(left) - quint64(right));
            else if (op == "*") left = qint64(quint64(left) * quint64(right));
            else if (right == 0) throw SyntaxError{QStringLiteral("Division by zero in #if."), place};
            else if (op == "/") left = left / right;
            else left = left % right;
        }
        return left;
    }

    qint64 unary(const std::vector<Token> &t, size_t &pos, Place place)
    {
        if (pos >= t.size())
            throw SyntaxError{QStringLiteral("The #if condition ends too early."), place};
        const Token &token = t[pos++];
        if (token.kind == Tok::Int)
            return token.i;
        if (token.kind == Tok::Punct) {
            if (token.text == "!")
                return !unary(t, pos, place);
            if (token.text == "-")
                return -unary(t, pos, place);
            if (token.text == "+")
                return unary(t, pos, place);
            if (token.text == "~")
                return ~unary(t, pos, place);
            if (token.text == "(") {
                const qint64 value = conditional(t, pos, place);
                if (!is(t, pos, ")"))
                    throw SyntaxError{QStringLiteral("')' is missing in the #if condition."), place};
                ++pos;
                return value;
            }
        }
        throw SyntaxError{QStringLiteral("Cannot read the #if condition."), place};
    }

    IncludeFn m_include;
    QStringList *m_files;
    QHash<QByteArray, Macro> m_macros;
    QSet<QString> m_once;
    QString m_currentInclude;
    std::vector<Cond> m_conds;
    std::vector<Token> m_out;
    int m_pack = 0;
    std::vector<int> m_packStack;
};

} // namespace

std::vector<Token> preprocess(const QString &source, const QString &fileName, const IncludeFn &include, QStringList *files)
{
    Preprocessor preprocessor(include, files);
    return preprocessor.run(source, fileName);
}

} // namespace wplus::bt
