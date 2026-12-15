#include "Yara.h"

#include "core/StackBudget.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace wplus::Yara {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::Yara", text);
}

// ---------------------------------------------------------------- compiled form

struct HexElem
{
    enum class Kind { Byte, Jump, Alt };
    Kind kind = Kind::Byte;
    quint8 value = 0;
    quint8 mask = 0xFF;
    bool negate = false;
    int min = 0;
    int max = 0; // -1: unbounded
    std::vector<std::vector<HexElem>> alts;
};
using HexSeq = std::vector<HexElem>;

struct Literal
{
    QByteArray bytes;
    QByteArray masks;
    bool wide = false;
    bool xorScan = false;
    int xorMin = 0;
    int xorMax = 0;
};

struct StringDef
{
    enum class Kind { Text, Hex, Regex };
    Kind kind = Kind::Text;
    QString id;
    qint64 offset = 0;
    qint64 length = 0;
    bool nocase = false;
    bool wide = false;
    bool ascii = false;
    bool fullword = false;
    bool isPrivate = false;
    bool referenced = false;
    std::vector<Literal> literals; // text strings
    HexSeq hex;
    QRegularExpression regex;
};

enum class Op {
    Int, Float, Str, Filesize, Entrypoint,
    StrFound, StrAt, StrIn, StrCount, StrCountIn, StrOffset, StrLength,
    Read, Not, Neg, BitNot, Defined, And, Or,
    Add, Sub, Mul, Div, Mod, Shl, Shr, BitAnd, BitOr, BitXor,
    Lt, Le, Gt, Ge, Eq, Ne,
    Contains, IContains, StartsWith, IStartsWith, EndsWith, IEndsWith, IEquals, Matches,
    OfStrings, OfRules, ForOf, ForIn, Var, RuleRef, Module,
};

enum class Quant { All, Any, None, Count, Percent };

enum class Fn {
    MathEntropy, MathMean, MathDeviation, MathCount, MathPercentage, MathMin, MathMax, MathAbs, MathToNumber, MathInRange,
    HashMd5, HashSha1, HashSha256, HashCrc32, HashChecksum32,
    PeIsPe, PeMachine, PeNumberOfSections, PeTimestamp, PeEntryPoint, PeEntryPointRaw, PeImageBase, PeCharacteristics,
    PeSubsystem, PeDllCharacteristics, PeSizeOfImage, PeIsDll, PeIs32, PeIs64,
    PeSectionName, PeSectionVirtualAddress, PeSectionVirtualSize, PeSectionRawOffset, PeSectionRawSize, PeSectionCharacteristics,
    Constant,
};

struct Expr;
using ExprP = std::shared_ptr<Expr>;

struct Expr
{
    Op op = Op::Int;
    qint64 i = 0;
    double f = 0;
    QByteArray s;
    QRegularExpression re;
    int str = -1;          // string index; -1: the loop's "$"
    std::vector<int> set;  // strings or rules
    ExprP a, b, c;
    std::vector<ExprP> list;
    Quant quant = Quant::Any;
    ExprP count;           // Quant::Count / Percent
    int width = 0;         // Read: bytes
    bool isSigned = false;
    bool bigEndian = false;
    int var = 0;           // ForIn / Var: the slot
    Fn fn = Fn::Constant;

    Expr() = default;
    Expr(const Expr &) = default;
    Expr &operator=(const Expr &) = default;
    // Without recursion: a long chain ("1+1+1+...", built by loops) would otherwise end its
    // life one stack frame per node.
    ~Expr()
    {
        std::vector<ExprP> pending;
        const auto take = [&pending](Expr &e) {
            for (ExprP *kid : {&e.a, &e.b, &e.c, &e.count})
                if (*kid)
                    pending.push_back(std::move(*kid));
            for (ExprP &kid : e.list)
                if (kid)
                    pending.push_back(std::move(kid));
            e.list.clear();
        };
        take(*this);
        while (!pending.empty()) {
            ExprP kid = std::move(pending.back());
            pending.pop_back();
            if (kid.use_count() == 1)
                take(*kid); // its children move here, so it dies without any
        }
    }
};

// How deep a condition may be: evaluating it recurses once per level (a chain of 300
// "or" is 300 levels). Parentheses, "not" and "-" also recurse in the parser, with more
// stack per level, so they have a lower limit.
constexpr int kMaxConditionDepth = 500;
constexpr int kMaxNesting = 100;

int conditionDepth(const ExprP &root)
{
    int deepest = 0;
    std::vector<std::pair<const Expr *, int>> pending{{root.get(), 1}};
    while (!pending.empty()) {
        const auto [e, depth] = pending.back();
        pending.pop_back();
        if (!e)
            continue;
        deepest = std::max(deepest, depth);
        if (deepest > kMaxConditionDepth)
            break;
        for (const ExprP *kid : {&e->a, &e->b, &e->c, &e->count})
            pending.push_back({kid->get(), depth + 1});
        for (const ExprP &kid : e->list)
            pending.push_back({kid.get(), depth + 1});
    }
    return deepest;
}

struct Rule
{
    QString name;
    QStringList tags;
    QList<QPair<QString, QString>> meta;
    bool isPrivate = false;
    bool isGlobal = false;
    int line = 0;
    std::vector<StringDef> strings;
    ExprP condition;
    int slotCount = 0;
};

} // namespace

struct Rules
{
    std::vector<Rule> rules;
};

bool CompileResult::hasErrors() const
{
    return std::any_of(problems.begin(), problems.end(), [](const Problem &p) { return !p.warning; });
}

namespace {

// ---------------------------------------------------------------- lexer

struct CompileError
{
    qint64 offset = 0;
    qint64 length = 0;
    QString message;
};

struct Token
{
    enum class Type { End, Ident, StringId, Number, Float, Text, Punct };
    Type type = Type::End;
    QByteArray text;   // identifier, punctuation, decoded text string, string id name
    char prefix = 0;   // '$', '#', '@', '!'
    bool wildcard = false;
    qint64 number = 0;
    double real = 0;
    qint64 offset = 0;
    qint64 length = 0;
    bool is(const char *punct) const { return type == Type::Punct && text == punct; }
    bool isWord(const char *word) const { return type == Type::Ident && text == word; }
};

const QSet<QByteArray> &keywords()
{
    static const QSet<QByteArray> words = {
        "all", "and", "any", "ascii", "at", "base64", "base64wide", "condition", "contains", "defined", "endswith",
        "entrypoint", "false", "filesize", "for", "fullword", "global", "icontains", "iendswith", "iequals", "import",
        "in", "include", "int16", "int16be", "int32", "int32be", "int8", "int8be", "istartswith", "matches", "meta",
        "nocase", "none", "not", "of", "or", "private", "rule", "startswith", "strings", "them", "true", "uint16",
        "uint16be", "uint32", "uint32be", "uint8", "uint8be", "wide", "xor"};
    return words;
}

bool isIdentStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentChar(char c)
{
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

class Lexer
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Yara)

public:
    explicit Lexer(const QByteArray &source) : m_src(source) {}

    qint64 position() const { return m_pos; }
    void setPosition(qint64 pos) { m_pos = pos; }
    char at(qint64 pos) const { return pos < m_src.size() ? m_src[pos] : '\0'; }
    const QByteArray &source() const { return m_src; }

    void skipSpace()
    {
        for (;;) {
            while (m_pos < m_src.size() && (m_src[m_pos] == ' ' || m_src[m_pos] == '\t' || m_src[m_pos] == '\r'
                                            || m_src[m_pos] == '\n' || m_src[m_pos] == '\f' || m_src[m_pos] == '\v'))
                ++m_pos;
            if (at(m_pos) == '/' && at(m_pos + 1) == '/') {
                while (m_pos < m_src.size() && m_src[m_pos] != '\n')
                    ++m_pos;
                continue;
            }
            if (at(m_pos) == '/' && at(m_pos + 1) == '*') {
                const qint64 end = m_src.indexOf("*/", m_pos + 2);
                if (end < 0)
                    throw CompileError{m_pos, 2, tr("The comment is not closed (*/ is missing).")};
                m_pos = end + 2;
                continue;
            }
            return;
        }
    }

    Token next()
    {
        skipSpace();
        Token t;
        t.offset = m_pos;
        if (m_pos >= m_src.size()) {
            t.type = Token::Type::End;
            return t;
        }
        const char c = m_src[m_pos];
        if (isIdentStart(c)) {
            qint64 end = m_pos;
            while (end < m_src.size() && isIdentChar(m_src[end]))
                ++end;
            t.type = Token::Type::Ident;
            t.text = m_src.mid(m_pos, end - m_pos);
            m_pos = end;
        } else if (c == '$' || c == '#' || c == '@' || (c == '!' && at(m_pos + 1) != '=')) {
            qint64 end = m_pos + 1;
            while (end < m_src.size() && isIdentChar(m_src[end]))
                ++end;
            t.type = Token::Type::StringId;
            t.prefix = c;
            t.text = m_src.mid(m_pos + 1, end - m_pos - 1);
            if (at(end) == '*') {
                t.wildcard = true;
                ++end;
            }
            m_pos = end;
        } else if (c >= '0' && c <= '9') {
            lexNumber(t);
        } else if (c == '"') {
            t.type = Token::Type::Text;
            t.text = lexText();
        } else {
            static const char *const two[] = {"==", "!=", "<=", ">=", "<<", ">>", ".."};
            t.type = Token::Type::Punct;
            for (const char *p : two) {
                if (c == p[0] && at(m_pos + 1) == p[1]) {
                    t.text = p;
                    m_pos += 2;
                    break;
                }
            }
            if (t.text.isEmpty()) {
                if (c == '\0' || !std::strchr("()[]{},:=<>+-*\\%&|^~.", c))
                    throw CompileError{m_pos, 1, tr("Unexpected character \"%1\".").arg(QChar::fromLatin1(c))};
                t.text = QByteArray(1, c);
                ++m_pos;
            }
        }
        t.length = m_pos - t.offset;
        return t;
    }

    Token peek()
    {
        const qint64 saved = m_pos;
        Token t = next();
        m_pos = saved;
        return t;
    }

    // A "..." string at the current position; the escapes \" \\ \t \n \r \xHH.
    QByteArray lexText()
    {
        const qint64 start = m_pos;
        QByteArray out;
        ++m_pos;
        for (;;) {
            if (m_pos >= m_src.size() || m_src[m_pos] == '\n')
                throw CompileError{start, m_pos - start, tr("The string is not closed.")};
            const char c = m_src[m_pos];
            if (c == '"') {
                ++m_pos;
                return out;
            }
            if (c != '\\') {
                out += c;
                ++m_pos;
                continue;
            }
            const char e = at(m_pos + 1);
            if (e == 'x') {
                const int h = hexDigit(at(m_pos + 2));
                const int l = hexDigit(at(m_pos + 3));
                if (h < 0 || l < 0)
                    throw CompileError{m_pos, 2, tr("\\x needs two hex digits.")};
                out += char(h * 16 + l);
                m_pos += 4;
                continue;
            }
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case 't': out += '\t'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            default:
                throw CompileError{m_pos, 2, tr("Unknown escape sequence \\%1.").arg(QChar::fromLatin1(e))};
            }
            m_pos += 2;
        }
    }

    // A /regex/flags at the current position: the pattern as written and the flags.
    std::pair<QByteArray, QByteArray> lexRegex()
    {
        const qint64 start = m_pos;
        QByteArray pattern;
        ++m_pos;
        bool inClass = false;
        for (;;) {
            if (m_pos >= m_src.size() || m_src[m_pos] == '\n')
                throw CompileError{start, m_pos - start, tr("The regular expression is not closed.")};
            const char c = m_src[m_pos];
            if (c == '\\' && m_pos + 1 < m_src.size()) {
                if (m_src[m_pos + 1] == '/')
                    pattern += '/';
                else
                    pattern += m_src.mid(m_pos, 2);
                m_pos += 2;
                continue;
            }
            if (c == '[')
                inClass = true;
            else if (c == ']')
                inClass = false;
            else if (c == '/' && !inClass)
                break;
            pattern += c;
            ++m_pos;
        }
        ++m_pos;
        QByteArray flags;
        while (at(m_pos) == 'i' || at(m_pos) == 's')
            flags += m_src[m_pos++];
        return {pattern, flags};
    }

private:
    void lexNumber(Token &t)
    {
        qint64 end = m_pos;
        bool isHex = false;
        bool isOctal = false;
        if (at(end) == '0' && (at(end + 1) == 'x' || at(end + 1) == 'X')) {
            isHex = true;
            end += 2;
            while (hexDigit(at(end)) >= 0)
                ++end;
        } else if (at(end) == '0' && at(end + 1) == 'o') {
            isOctal = true;
            end += 2;
            while (at(end) >= '0' && at(end) <= '7')
                ++end;
        } else {
            while (at(end) >= '0' && at(end) <= '9')
                ++end;
            if (at(end) == '.' && at(end + 1) >= '0' && at(end + 1) <= '9') {
                ++end;
                while (at(end) >= '0' && at(end) <= '9')
                    ++end;
                t.type = Token::Type::Float;
                t.real = m_src.mid(m_pos, end - m_pos).toDouble();
                m_pos = end;
                return;
            }
        }
        bool ok = false;
        const QByteArray digits = m_src.mid(m_pos, end - m_pos);
        qint64 value = 0;
        if (isHex)
            value = qint64(digits.mid(2).toULongLong(&ok, 16));
        else if (isOctal)
            value = qint64(digits.mid(2).toULongLong(&ok, 8));
        else
            value = qint64(digits.toULongLong(&ok, 10));
        if (!ok)
            throw CompileError{m_pos, end - m_pos, tr("Invalid number.")};
        if (!isHex && !isOctal && (at(end) == 'K' || at(end) == 'M') && at(end + 1) == 'B') {
            const qint64 unit = at(end) == 'K' ? 1024 : 1024 * 1024;
            if (value > std::numeric_limits<qint64>::max() / unit)
                throw CompileError{m_pos, end + 2 - m_pos, tr("Invalid number.")};
            value *= unit;
            end += 2;
        }
        if (isIdentChar(at(end)))
            throw CompileError{m_pos, end - m_pos + 1, tr("Invalid number.")};
        t.type = Token::Type::Number;
        t.number = value;
        m_pos = end;
    }

    const QByteArray &m_src;
    qint64 m_pos = 0;
};

// ---------------------------------------------------------------- string patterns

QByteArray toWide(const QByteArray &text)
{
    QByteArray out;
    out.reserve(text.size() * 2);
    for (char c : text) {
        out += c;
        out += '\0';
    }
    return out;
}

// The base64 forms of `text` at the three alignments, without the characters that depend on
// the bytes around it (as YARA does).
QList<QByteArray> base64Forms(const QByteArray &text, const QByteArray &alphabet)
{
    static const QByteArray standard = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const QByteArray &abc = alphabet.isEmpty() ? standard : alphabet;
    QList<QByteArray> forms;
    for (int shift = 0; shift < 3; ++shift) {
        QByteArray input = QByteArray(shift, '\0') + text;
        QByteArray encoded = input.toBase64(QByteArray::OmitTrailingEquals);
        if (!alphabet.isEmpty()) {
            for (char &c : encoded)
                c = abc[standard.indexOf(c)];
        }
        // Leading characters that also hold the padding bytes, trailing ones that depend on
        // what follows.
        const int lead = shift == 0 ? 0 : shift == 1 ? 2 : 3;
        const int rest = int(input.size() % 3);
        const int trail = rest == 0 ? 0 : 1;
        if (encoded.size() - lead - trail > 0)
            forms << encoded.mid(lead, encoded.size() - lead - trail);
    }
    return forms;
}

bool isAlnum(uchar c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// ---------------------------------------------------------------- parser

struct ModuleSet
{
    QSet<QString> imported;
};

class Parser
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Yara)

public:
    Parser(const QByteArray &source, Rules &rules, QHash<QString, int> &ruleIndex, QSet<QString> &allRuleNames,
           ModuleSet &modules, QList<Problem> &problems, const IncludeReader &include, int depth)
        : m_lex(source), m_rules(rules), m_ruleIndex(ruleIndex), m_allRuleNames(allRuleNames), m_modules(modules),
          m_problems(problems), m_include(include), m_depth(depth)
    {
    }

    int ruleCount() const { return m_ruleCount; }

    void run()
    {
        for (;;) {
            const qint64 itemStart = m_lex.position();
            try {
                Token t = m_lex.next();
                if (t.type == Token::Type::End)
                    return;
                if (t.isWord("import")) {
                    const Token name = expectText();
                    const QString module = QString::fromUtf8(name.text);
                    if (module != QLatin1String("pe") && module != QLatin1String("math") && module != QLatin1String("hash"))
                        warn(name, tr("The module \"%1\" is not supported; rules that use it are skipped.").arg(module));
                    m_modules.imported.insert(module);
                } else if (t.isWord("include")) {
                    includeFile(expectText());
                } else if (t.isWord("rule") || t.isWord("private") || t.isWord("global")) {
                    ++m_ruleCount;
                    parseRule(t);
                } else {
                    throw CompileError{t.offset, t.length, tr("A rule, import or include is expected here.")};
                }
            } catch (const CompileError &e) {
                error(e);
                recover(std::max(itemStart, e.offset) + 1);
            }
        }
    }

private:
    // ---- problems
    int lineOf(qint64 offset) const
    {
        return int(std::count(m_lex.source().constBegin(), m_lex.source().constBegin() + std::min<qint64>(offset, m_lex.source().size()), '\n')) + 1;
    }
    void error(const CompileError &e) { m_problems << Problem{lineOf(e.offset), e.offset, e.length, e.message, false}; }
    void warn(const Token &t, const QString &message) { m_problems << Problem{lineOf(t.offset), t.offset, t.length, message, true}; }

    // Continues at the next "rule" that starts a line (after a "private"/"global").
    void recover(qint64 from)
    {
        static const QRegularExpression next(QStringLiteral("(?m)^[ \\t]*(?:(?:private|global)\\s+)*rule\\b"));
        const QString text = QString::fromLatin1(m_lex.source());
        const QRegularExpressionMatch m = next.match(text, from);
        m_lex.setPosition(m.hasMatch() ? m.capturedStart() : m_lex.source().size());
    }

    Token expect(const char *punct)
    {
        Token t = m_lex.next();
        if (!t.is(punct))
            throw CompileError{t.offset, t.length, tr("\"%1\" is expected here.").arg(QLatin1String(punct))};
        return t;
    }
    Token expectWord(const char *word)
    {
        Token t = m_lex.next();
        if (!t.isWord(word))
            throw CompileError{t.offset, t.length, tr("\"%1\" is expected here.").arg(QLatin1String(word))};
        return t;
    }
    Token expectText()
    {
        Token t = m_lex.next();
        if (t.type != Token::Type::Text)
            throw CompileError{t.offset, t.length, tr("A string in quotes is expected here.")};
        return t;
    }
    Token expectIdent()
    {
        Token t = m_lex.next();
        if (t.type != Token::Type::Ident || keywords().contains(t.text))
            throw CompileError{t.offset, t.length, tr("A name is expected here.")};
        return t;
    }

    void includeFile(const Token &name)
    {
        const QString file = QString::fromUtf8(name.text);
        if (!m_include)
            throw CompileError{name.offset, name.length, tr("Includes are not possible here.")};
        if (m_depth >= 16)
            throw CompileError{name.offset, name.length, tr("Too many nested includes.")};
        QString why;
        const std::optional<QByteArray> text = m_include(file, &why);
        if (!text)
            throw CompileError{name.offset, name.length, tr("Cannot read \"%1\": %2").arg(file, why)};
        QList<Problem> inner;
        Parser parser(*text, m_rules, m_ruleIndex, m_allRuleNames, m_modules, inner, m_include, m_depth + 1);
        parser.run();
        m_ruleCount += parser.ruleCount();
        for (const Problem &p : inner)
            m_problems << Problem{lineOf(name.offset), name.offset, name.length,
                                  tr("%1, line %2: %3").arg(file).arg(p.line).arg(p.message), p.warning};
    }

    // ---- rules
    void parseRule(Token t)
    {
        Rule rule;
        while (t.isWord("private") || t.isWord("global")) {
            (t.isWord("private") ? rule.isPrivate : rule.isGlobal) = true;
            t = m_lex.next();
        }
        if (!t.isWord("rule"))
            throw CompileError{t.offset, t.length, tr("\"rule\" is expected here.")};
        const Token name = expectIdent();
        rule.name = QString::fromLatin1(name.text);
        rule.line = lineOf(name.offset);
        if (m_allRuleNames.contains(rule.name))
            throw CompileError{name.offset, name.length, tr("The rule \"%1\" exists already.").arg(rule.name)};
        m_allRuleNames.insert(rule.name);
        Token n = m_lex.next();
        if (n.is(":")) {
            for (n = m_lex.next(); n.type == Token::Type::Ident && !n.is("{"); n = m_lex.next())
                rule.tags << QString::fromLatin1(n.text);
        }
        if (!n.is("{"))
            throw CompileError{n.offset, n.length, tr("\"{\" is expected here.")};
        m_current = &rule;
        m_stringIndex.clear();
        m_vars.clear();
        m_maxSlots = 0;
        bool hasCondition = false;
        for (;;) {
            Token section = m_lex.next();
            if (section.is("}"))
                break;
            if (section.type != Token::Type::Ident)
                throw CompileError{section.offset, section.length, tr("meta:, strings: or condition: is expected here.")};
            expect(":");
            if (section.text == "meta")
                parseMeta(rule);
            else if (section.text == "strings")
                parseStrings(rule);
            else if (section.text == "condition") {
                const qint64 start = m_lex.peek().offset;
                rule.condition = parseExpr();
                if (conditionDepth(rule.condition) > kMaxConditionDepth)
                    throw CompileError{start, 0, tr("The condition is nested too deeply.")};
                hasCondition = true;
            } else
                throw CompileError{section.offset, section.length, tr("meta:, strings: or condition: is expected here.")};
        }
        if (!hasCondition)
            throw CompileError{name.offset, name.length, tr("The rule has no condition.")};
        rule.slotCount = m_maxSlots;
        for (const StringDef &s : rule.strings) {
            if (!s.referenced)
                m_problems << Problem{lineOf(s.offset), s.offset, s.length,
                                      tr("The string %1 is not used in the condition.").arg(s.id), true};
        }
        m_current = nullptr;
        m_ruleIndex.insert(rule.name, int(m_rules.rules.size()));
        m_rules.rules.push_back(std::move(rule));
    }

    void parseMeta(Rule &rule)
    {
        for (;;) {
            const Token key = m_lex.peek();
            if (key.type != Token::Type::Ident)
                return;
            m_lex.next();
            if (m_lex.peek().is(":")) { // the next section
                m_lex.setPosition(key.offset);
                return;
            }
            expect("=");
            Token value = m_lex.next();
            QString text;
            if (value.type == Token::Type::Text)
                text = QString::fromUtf8(value.text);
            else if (value.type == Token::Type::Number)
                text = QString::number(value.number);
            else if (value.is("-")) {
                value = m_lex.next();
                if (value.type != Token::Type::Number)
                    throw CompileError{value.offset, value.length, tr("A number is expected here.")};
                text = QString::number(-value.number);
            } else if (value.isWord("true") || value.isWord("false"))
                text = QString::fromLatin1(value.text);
            else
                throw CompileError{value.offset, value.length, tr("A string, number, true or false is expected here.")};
            rule.meta << qMakePair(QString::fromLatin1(key.text), text);
        }
    }

    void parseStrings(Rule &rule)
    {
        for (;;) {
            const Token id = m_lex.peek();
            if (id.type != Token::Type::StringId)
                return;
            m_lex.next();
            if (id.prefix != '$' || id.wildcard)
                throw CompileError{id.offset, id.length, tr("A string identifier like $a is expected here.")};
            StringDef def;
            def.id = QStringLiteral("$") + QString::fromLatin1(id.text);
            def.offset = id.offset;
            if (!id.text.isEmpty()) {
                if (m_stringIndex.contains(def.id))
                    throw CompileError{id.offset, id.length, tr("The string %1 exists already.").arg(def.id)};
                m_stringIndex.insert(def.id, int(rule.strings.size()));
            }
            expect("=");
            m_lex.skipSpace();
            const qint64 valueStart = m_lex.position();
            const char c = m_lex.at(valueStart);
            QByteArray text;
            QByteArray pattern;
            QByteArray flags;
            if (c == '"') {
                def.kind = StringDef::Kind::Text;
                text = m_lex.lexText();
                if (text.isEmpty())
                    throw CompileError{valueStart, m_lex.position() - valueStart, tr("The string is empty.")};
            } else if (c == '{') {
                def.kind = StringDef::Kind::Hex;
                def.hex = parseHex();
            } else if (c == '/') {
                def.kind = StringDef::Kind::Regex;
                std::tie(pattern, flags) = m_lex.lexRegex();
            } else {
                const Token bad = m_lex.next();
                throw CompileError{bad.offset, bad.length, tr("A string, hex string or regular expression is expected here.")};
            }
            def.length = m_lex.position() - def.offset;
            // Modifiers.
            bool xorMod = false;
            int xorMin = 0;
            int xorMax = 255;
            bool base64 = false;
            bool base64wide = false;
            QByteArray alphabet;
            QSet<QByteArray> seen;
            for (;;) {
                const Token m = m_lex.peek();
                static const QSet<QByteArray> names = {"nocase", "wide", "ascii", "fullword", "private", "xor", "base64", "base64wide"};
                if (m.type != Token::Type::Ident || !names.contains(m.text))
                    break;
                m_lex.next();
                if (seen.contains(m.text))
                    throw CompileError{m.offset, m.length, tr("The modifier \"%1\" is given twice.").arg(QString::fromLatin1(m.text))};
                seen.insert(m.text);
                const bool allowed = def.kind == StringDef::Kind::Text
                                     || m.text == "private"
                                     || (def.kind == StringDef::Kind::Regex
                                         && (m.text == "nocase" || m.text == "wide" || m.text == "ascii" || m.text == "fullword"));
                if (!allowed)
                    throw CompileError{m.offset, m.length, tr("The modifier \"%1\" is not possible for this kind of string.").arg(QString::fromLatin1(m.text))};
                if (m.text == "nocase")
                    def.nocase = true;
                else if (m.text == "wide")
                    def.wide = true;
                else if (m.text == "ascii")
                    def.ascii = true;
                else if (m.text == "fullword")
                    def.fullword = true;
                else if (m.text == "private")
                    def.isPrivate = true;
                else if (m.text == "xor") {
                    xorMod = true;
                    if (m_lex.peek().is("(")) {
                        m_lex.next();
                        const Token lo = m_lex.next();
                        if (lo.type != Token::Type::Number || lo.number > 255)
                            throw CompileError{lo.offset, lo.length, tr("A number from 0 to 255 is expected here.")};
                        xorMin = xorMax = int(lo.number);
                        if (m_lex.peek().is("-")) {
                            m_lex.next();
                            const Token hi = m_lex.next();
                            if (hi.type != Token::Type::Number || hi.number > 255 || hi.number < lo.number)
                                throw CompileError{hi.offset, hi.length, tr("A number from %1 to 255 is expected here.").arg(lo.number)};
                            xorMax = int(hi.number);
                        }
                        expect(")");
                    }
                } else {
                    (m.text == "base64" ? base64 : base64wide) = true;
                    if (m_lex.peek().is("(")) {
                        m_lex.next();
                        const Token abc = expectText();
                        if (abc.text.size() != 64)
                            throw CompileError{abc.offset, abc.length, tr("The base64 alphabet needs 64 characters.")};
                        alphabet = abc.text;
                        expect(")");
                    }
                }
                def.length = m_lex.position() - def.offset;
            }
            if (def.nocase && xorMod)
                throw CompileError{def.offset, def.length, tr("nocase and xor cannot be combined.")};
            if ((base64 || base64wide) && (def.nocase || xorMod || def.fullword))
                throw CompileError{def.offset, def.length, tr("base64 cannot be combined with nocase, xor or fullword.")};
            if (!def.wide)
                def.ascii = true;
            if (def.kind == StringDef::Kind::Text)
                buildLiterals(def, text, xorMod, xorMin, xorMax, base64, base64wide, alphabet);
            else if (def.kind == StringDef::Kind::Regex) {
                QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
                if (flags.contains('i') || def.nocase)
                    options |= QRegularExpression::CaseInsensitiveOption;
                if (flags.contains('s'))
                    options |= QRegularExpression::DotMatchesEverythingOption;
                def.regex = QRegularExpression(QString::fromLatin1(pattern), options);
                if (!def.regex.isValid())
                    throw CompileError{valueStart, def.length - (valueStart - def.offset),
                                       tr("Invalid regular expression: %1").arg(def.regex.errorString())};
            }
            rule.strings.push_back(std::move(def));
        }
    }

    static void buildLiterals(StringDef &def, const QByteArray &text, bool xorMod, int xorMin, int xorMax, bool base64,
                              bool base64wide, const QByteArray &alphabet)
    {
        QList<QPair<QByteArray, bool>> forms; // bytes, wide
        if (base64 || base64wide) {
            for (const QByteArray &form : base64Forms(text, alphabet)) {
                if (base64)
                    forms << qMakePair(form, false);
                if (base64wide)
                    forms << qMakePair(toWide(form), true);
            }
        } else {
            if (def.ascii)
                forms << qMakePair(text, false);
            if (def.wide)
                forms << qMakePair(toWide(text), true);
        }
        for (const auto &[bytes, wide] : forms) {
            Literal lit;
            lit.bytes = bytes;
            lit.masks = QByteArray(bytes.size(), char(0xFF));
            lit.wide = wide;
            if (def.nocase) {
                for (qsizetype i = 0; i < bytes.size(); ++i) {
                    const char c = bytes[i];
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                        lit.masks[i] = char(0xDF);
                        lit.bytes[i] = char(c & 0xDF);
                    }
                }
            }
            if (xorMod) {
                lit.xorScan = true;
                lit.xorMin = xorMin;
                lit.xorMax = xorMax;
            }
            def.literals.push_back(lit);
        }
    }

    // ---- hex strings
    HexSeq parseHex()
    {
        const qint64 start = m_lex.position();
        m_hexPos = start + 1; // after '{'
        HexSeq seq = parseHexSeq('}');
        if (seq.empty())
            throw CompileError{start, m_lex.position() - start, tr("The hex string is empty.")};
        if (seq.front().kind == HexElem::Kind::Jump || seq.back().kind == HexElem::Kind::Jump)
            throw CompileError{start, m_lex.position() - start, tr("A hex string cannot start or end with a jump.")};
        return seq;
    }

    void hexSpace()
    {
        m_lex.setPosition(m_hexPos);
        m_lex.skipSpace();
        m_hexPos = m_lex.position();
    }

    HexSeq parseHexSeq(char close)
    {
        // m_hexPos was moved past the opening character by the caller.
        HexSeq seq;
        for (;;) {
            hexSpace();
            const char c = m_lex.at(m_hexPos);
            if (c == close || (close == ')' && c == '|')) {
                ++m_hexPos;
                m_lex.setPosition(m_hexPos);
                m_hexClosedBy = c;
                return seq;
            }
            if (c == '\0')
                throw CompileError{m_hexPos, 0, tr("The hex string is not closed.")};
            if (c == '[') {
                HexElem jump;
                jump.kind = HexElem::Kind::Jump;
                ++m_hexPos;
                const auto number = [this]() -> int {
                    hexSpace();
                    qint64 end = m_hexPos;
                    while (m_lex.at(end) >= '0' && m_lex.at(end) <= '9')
                        ++end;
                    if (end == m_hexPos)
                        return -1;
                    const int value = m_lex.source().mid(m_hexPos, end - m_hexPos).toInt();
                    m_hexPos = end;
                    return value;
                };
                const qint64 jumpStart = m_hexPos - 1;
                const int lo = number();
                hexSpace();
                if (m_lex.at(m_hexPos) == '-') {
                    ++m_hexPos;
                    const int hi = number();
                    jump.min = lo < 0 ? 0 : lo;
                    jump.max = hi;
                } else {
                    if (lo < 0)
                        throw CompileError{jumpStart, 1, tr("A jump needs a length, like [4] or [2-8].")};
                    jump.min = jump.max = lo;
                }
                hexSpace();
                if (m_lex.at(m_hexPos) != ']')
                    throw CompileError{m_hexPos, 1, tr("\"]\" is expected here.")};
                ++m_hexPos;
                if (jump.max >= 0 && jump.max < jump.min)
                    throw CompileError{jumpStart, m_hexPos - jumpStart, tr("The jump's end is smaller than its start.")};
                seq.push_back(jump);
                continue;
            }
            if (c == '(') {
                HexElem alt;
                alt.kind = HexElem::Kind::Alt;
                const qint64 altStart = m_hexPos;
                ++m_hexPos;
                for (;;) {
                    alt.alts.push_back(parseHexSeq(')'));
                    if (alt.alts.back().empty())
                        throw CompileError{altStart, m_hexPos - altStart, tr("An alternative is empty.")};
                    if (m_hexClosedBy == ')')
                        break;
                }
                seq.push_back(std::move(alt));
                continue;
            }
            HexElem byte;
            qint64 p = m_hexPos;
            if (m_lex.at(p) == '~') {
                byte.negate = true;
                ++p;
            }
            const char hi = m_lex.at(p);
            const char lo = m_lex.at(p + 1);
            const auto nibble = [](char d, int &value, int &mask) {
                if (d == '?') {
                    value = 0;
                    mask = 0;
                    return true;
                }
                value = hexDigit(d);
                mask = 0xF;
                return value >= 0;
            };
            int hv = 0, hm = 0, lv = 0, lm = 0;
            if (!nibble(hi, hv, hm) || !nibble(lo, lv, lm))
                throw CompileError{m_hexPos, std::max<qint64>(1, p + 2 - m_hexPos), tr("Two hex digits or ?? are expected here.")};
            byte.value = quint8((hv << 4) | lv);
            byte.mask = quint8((hm << 4) | lm);
            if (byte.negate && byte.mask == 0)
                throw CompileError{m_hexPos, p + 2 - m_hexPos, tr("~?? is not possible.")};
            m_hexPos = p + 2;
            seq.push_back(byte);
        }
    }

    // ---- conditions
    ExprP node(Op op)
    {
        auto e = std::make_shared<Expr>();
        e->op = op;
        return e;
    }

    // Parentheses, "not" and "-" recurse: a guard per level keeps a file of "((((" from
    // running out of stack (worker threads have 1 MB on Windows).
    struct Nesting
    {
        Nesting(Parser &parser, const Token &at)
            : m_parser(parser)
        {
            if (++m_parser.m_nesting > kMaxNesting || m_parser.m_stack.exhausted()) {
                --m_parser.m_nesting;
                throw CompileError{at.offset, at.length, tr("The condition is nested too deeply.")};
            }
        }
        ~Nesting() { --m_parser.m_nesting; }
        Parser &m_parser;
    };

    ExprP parseExpr()
    {
        const Nesting nesting(*this, m_lex.peek());
        return parseOr();
    }

    ExprP parseOr()
    {
        ExprP left = parseAnd();
        while (m_lex.peek().isWord("or")) {
            m_lex.next();
            ExprP e = node(Op::Or);
            e->a = left;
            e->b = parseAnd();
            left = e;
        }
        return left;
    }

    ExprP parseAnd()
    {
        ExprP left = parseNot();
        while (m_lex.peek().isWord("and")) {
            m_lex.next();
            ExprP e = node(Op::And);
            e->a = left;
            e->b = parseNot();
            left = e;
        }
        return left;
    }

    ExprP parseNot()
    {
        const Token t = m_lex.peek();
        if (t.isWord("not") || t.isWord("defined")) {
            const Nesting nesting(*this, t);
            m_lex.next();
            ExprP e = node(t.isWord("not") ? Op::Not : Op::Defined);
            e->a = parseNot();
            return e;
        }
        return parseEquality();
    }

    ExprP parseEquality()
    {
        ExprP left = parseRelational();
        for (;;) {
            const Token t = m_lex.peek();
            Op op;
            if (t.is("=="))
                op = Op::Eq;
            else if (t.is("!="))
                op = Op::Ne;
            else if (t.isWord("contains"))
                op = Op::Contains;
            else if (t.isWord("icontains"))
                op = Op::IContains;
            else if (t.isWord("startswith"))
                op = Op::StartsWith;
            else if (t.isWord("istartswith"))
                op = Op::IStartsWith;
            else if (t.isWord("endswith"))
                op = Op::EndsWith;
            else if (t.isWord("iendswith"))
                op = Op::IEndsWith;
            else if (t.isWord("iequals"))
                op = Op::IEquals;
            else if (t.isWord("matches"))
                op = Op::Matches;
            else
                return left;
            m_lex.next();
            ExprP e = node(op);
            e->a = left;
            if (op == Op::Matches) {
                m_lex.skipSpace();
                if (m_lex.at(m_lex.position()) != '/') {
                    const Token bad = m_lex.peek();
                    throw CompileError{bad.offset, bad.length, tr("A regular expression like /abc/ is expected here.")};
                }
                const qint64 start = m_lex.position();
                const auto [pattern, flags] = m_lex.lexRegex();
                QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
                if (flags.contains('i'))
                    options |= QRegularExpression::CaseInsensitiveOption;
                if (flags.contains('s'))
                    options |= QRegularExpression::DotMatchesEverythingOption;
                e->re = QRegularExpression(QString::fromLatin1(pattern), options);
                if (!e->re.isValid())
                    throw CompileError{start, m_lex.position() - start, tr("Invalid regular expression: %1").arg(e->re.errorString())};
            } else {
                e->b = parseRelational();
            }
            left = e;
        }
    }

    ExprP parseRelational()
    {
        ExprP left = parseBitOr();
        for (;;) {
            const Token t = m_lex.peek();
            Op op;
            if (t.is("<"))
                op = Op::Lt;
            else if (t.is("<="))
                op = Op::Le;
            else if (t.is(">"))
                op = Op::Gt;
            else if (t.is(">="))
                op = Op::Ge;
            else
                return left;
            m_lex.next();
            ExprP e = node(op);
            e->a = left;
            e->b = parseBitOr();
            left = e;
        }
    }

    ExprP binaryLevel(ExprP (Parser::*next)(), std::initializer_list<std::pair<const char *, Op>> ops)
    {
        ExprP left = (this->*next)();
        for (;;) {
            const Token t = m_lex.peek();
            const auto it = std::find_if(ops.begin(), ops.end(), [&](const auto &p) { return t.is(p.first); });
            if (it == ops.end())
                return left;
            // "50% of them": the % belongs to the quantifier.
            if (it->second == Op::Mod) {
                const qint64 saved = m_lex.position();
                m_lex.next();
                const bool quantifier = m_lex.peek().isWord("of");
                m_lex.setPosition(saved);
                if (quantifier)
                    return left;
            }
            m_lex.next();
            ExprP e = node(it->second);
            e->a = left;
            e->b = (this->*next)();
            left = e;
        }
    }

    ExprP parseBitOr() { return binaryLevel(&Parser::parseBitXor, {{"|", Op::BitOr}}); }
    ExprP parseBitXor() { return binaryLevel(&Parser::parseBitAnd, {{"^", Op::BitXor}}); }
    ExprP parseBitAnd() { return binaryLevel(&Parser::parseShift, {{"&", Op::BitAnd}}); }
    ExprP parseShift() { return binaryLevel(&Parser::parseAdditive, {{"<<", Op::Shl}, {">>", Op::Shr}}); }
    ExprP parseAdditive() { return binaryLevel(&Parser::parseMultiplicative, {{"+", Op::Add}, {"-", Op::Sub}}); }
    ExprP parseMultiplicative()
    {
        return binaryLevel(&Parser::parseUnary, {{"*", Op::Mul}, {"\\", Op::Div}, {"%", Op::Mod}});
    }

    ExprP parseUnary()
    {
        const Token t = m_lex.peek();
        if (t.is("-") || t.is("~")) {
            const Nesting nesting(*this, t);
            m_lex.next();
            ExprP e = node(t.is("-") ? Op::Neg : Op::BitNot);
            e->a = parseUnary();
            return e;
        }
        ExprP primary = parsePrimary();
        // A quantifier: "2 of them", "50% of ($a*)", "#a of ...".
        const Token n = m_lex.peek();
        if (n.isWord("of"))
            return parseOf(Quant::Count, primary);
        if (n.is("%")) {
            const qint64 saved = m_lex.position();
            m_lex.next();
            if (m_lex.peek().isWord("of"))
                return parseOf(Quant::Percent, primary);
            m_lex.setPosition(saved);
        }
        return primary;
    }

    // After the quantifier: "of" set ["at" expr | "in" range].
    ExprP parseOf(Quant quant, ExprP count)
    {
        expectWord("of");
        ExprP e = node(Op::OfStrings);
        e->quant = quant;
        e->count = count;
        const bool strings = parseSet(e->set, true);
        if (!strings) {
            e->op = Op::OfRules;
            return e;
        }
        const Token t = m_lex.peek();
        if (t.isWord("at")) {
            m_lex.next();
            e->a = parseAdditive();
        } else if (t.isWord("in")) {
            m_lex.next();
            parseRange(e->a, e->b);
        }
        return e;
    }

    // "them", ($a, $b*) or (rule1, prefix*); true for strings.
    bool parseSet(std::vector<int> &set, bool rulesAllowed)
    {
        Token t = m_lex.next();
        if (t.isWord("them")) {
            if (m_current->strings.empty())
                throw CompileError{t.offset, t.length, tr("The rule has no strings.")};
            for (int i = 0; i < int(m_current->strings.size()); ++i) {
                set.push_back(i);
                m_current->strings[size_t(i)].referenced = true;
            }
            return true;
        }
        if (!t.is("("))
            throw CompileError{t.offset, t.length, tr("\"them\" or a list in parentheses is expected here.")};
        bool strings = false;
        bool rules = false;
        for (;;) {
            t = m_lex.next();
            if (t.type == Token::Type::StringId && t.prefix == '$') {
                strings = true;
                const QString name = QStringLiteral("$") + QString::fromLatin1(t.text);
                bool any = false;
                for (int i = 0; i < int(m_current->strings.size()); ++i) {
                    StringDef &s = m_current->strings[size_t(i)];
                    if (t.wildcard ? s.id.startsWith(name) : s.id == name) {
                        if (!t.wildcard && t.text.isEmpty())
                            continue;
                        set.push_back(i);
                        s.referenced = true;
                        any = true;
                    }
                }
                if (!any)
                    throw CompileError{t.offset, t.length, tr("The string %1 is not defined.").arg(name + (t.wildcard ? QStringLiteral("*") : QString()))};
            } else if (t.type == Token::Type::Ident && rulesAllowed && !keywords().contains(t.text)) {
                rules = true;
                const QString name = QString::fromLatin1(t.text);
                bool wildcard = false;
                if (m_lex.peek().is("*")) {
                    m_lex.next();
                    wildcard = true;
                }
                bool any = false;
                for (auto it = m_ruleIndex.cbegin(); it != m_ruleIndex.cend(); ++it) {
                    if (wildcard ? it.key().startsWith(name) : it.key() == name) {
                        set.push_back(it.value());
                        any = true;
                    }
                }
                if (!any)
                    throw CompileError{t.offset, t.length, unknownRule(name, wildcard)};
            } else {
                throw CompileError{t.offset, t.length, tr("A string identifier is expected here.")};
            }
            t = m_lex.next();
            if (t.is(")"))
                break;
            if (!t.is(","))
                throw CompileError{t.offset, t.length, tr("\",\" or \")\" is expected here.")};
        }
        if (strings && rules)
            throw CompileError{t.offset, t.length, tr("Strings and rules cannot be mixed in one set.")};
        std::sort(set.begin(), set.end());
        set.erase(std::unique(set.begin(), set.end()), set.end());
        return strings;
    }

    QString unknownRule(const QString &name, bool wildcard) const
    {
        if (!wildcard && m_allRuleNames.contains(name))
            return tr("The rule \"%1\" has errors.").arg(name);
        return tr("The rule \"%1\" is not defined (before this one).").arg(name + (wildcard ? QStringLiteral("*") : QString()));
    }

    void parseRange(ExprP &lo, ExprP &hi)
    {
        expect("(");
        lo = parseExpr();
        expect("..");
        hi = parseExpr();
        expect(")");
    }

    int stringRef(const Token &t)
    {
        if (t.wildcard)
            throw CompileError{t.offset, t.length, tr("A wildcard is only possible in a set like ($a*).")};
        if (t.text.isEmpty()) {
            if (m_forOfDepth == 0)
                throw CompileError{t.offset, t.length, tr("%1 without a name only works inside \"for ... of\".").arg(QChar::fromLatin1(t.prefix))};
            return -1;
        }
        const QString name = QStringLiteral("$") + QString::fromLatin1(t.text);
        const auto it = m_stringIndex.constFind(name);
        if (it == m_stringIndex.cend())
            throw CompileError{t.offset, t.length, tr("The string %1 is not defined.").arg(name)};
        m_current->strings[size_t(*it)].referenced = true;
        return *it;
    }

    ExprP parsePrimary()
    {
        Token t = m_lex.next();
        switch (t.type) {
        case Token::Type::End:
            throw CompileError{t.offset, 0, tr("The condition ends too early.")};
        case Token::Type::Number: {
            ExprP e = node(Op::Int);
            e->i = t.number;
            return e;
        }
        case Token::Type::Float: {
            ExprP e = node(Op::Float);
            e->f = t.real;
            return e;
        }
        case Token::Type::Text: {
            ExprP e = node(Op::Str);
            e->s = t.text;
            return e;
        }
        case Token::Type::StringId:
            return parseStringExpr(t);
        case Token::Type::Punct:
            if (t.is("(")) {
                ExprP e = parseExpr();
                expect(")");
                return e;
            }
            throw CompileError{t.offset, t.length, tr("Unexpected \"%1\".").arg(QString::fromLatin1(t.text))};
        case Token::Type::Ident:
            break;
        }
        const QByteArray &w = t.text;
        if (w == "true" || w == "false") {
            ExprP e = node(Op::Int);
            e->i = w == "true";
            return e;
        }
        if (w == "filesize")
            return node(Op::Filesize);
        if (w == "entrypoint")
            return node(Op::Entrypoint);
        if (w == "all" || w == "any" || w == "none") {
            if (!m_lex.peek().isWord("of"))
                throw CompileError{t.offset, t.length, tr("\"of\" is expected after \"%1\".").arg(QString::fromLatin1(w))};
            return parseOf(w == "all" ? Quant::All : w == "any" ? Quant::Any : Quant::None, nullptr);
        }
        if (w == "for")
            return parseFor(t);
        static const QRegularExpression readFn(QStringLiteral("^(u?)int(8|16|32)(be)?$"));
        if (const QRegularExpressionMatch m = readFn.match(QString::fromLatin1(w)); m.hasMatch()) {
            ExprP e = node(Op::Read);
            e->isSigned = m.captured(1).isEmpty();
            e->width = m.captured(2).toInt() / 8;
            e->bigEndian = !m.captured(3).isEmpty();
            expect("(");
            e->a = parseExpr();
            expect(")");
            return e;
        }
        if (keywords().contains(w))
            throw CompileError{t.offset, t.length, tr("Unexpected \"%1\".").arg(QString::fromLatin1(w))};
        const QString name = QString::fromLatin1(w);
        for (int i = int(m_vars.size()) - 1; i >= 0; --i) {
            if (m_vars[size_t(i)] == name) {
                ExprP e = node(Op::Var);
                e->var = i;
                return e;
            }
        }
        if (const auto it = m_ruleIndex.constFind(name); it != m_ruleIndex.cend()) {
            ExprP e = node(Op::RuleRef);
            e->i = *it;
            return e;
        }
        if (m_modules.imported.contains(name))
            return parseModule(t);
        if (name == QLatin1String("pe") || name == QLatin1String("math") || name == QLatin1String("hash"))
            throw CompileError{t.offset, t.length, tr("The module \"%1\" needs import \"%1\".").arg(name)};
        throw CompileError{t.offset, t.length, unknownRule(name, false)};
    }

    ExprP parseStringExpr(const Token &t)
    {
        const int index = stringRef(t);
        if (t.prefix == '$') {
            ExprP e = node(Op::StrFound);
            e->str = index;
            const Token n = m_lex.peek();
            if (n.isWord("at")) {
                m_lex.next();
                e->op = Op::StrAt;
                e->a = parseAdditive();
            } else if (n.isWord("in")) {
                m_lex.next();
                e->op = Op::StrIn;
                parseRange(e->a, e->b);
            }
            return e;
        }
        if (t.prefix == '#') {
            ExprP e = node(Op::StrCount);
            e->str = index;
            if (m_lex.peek().isWord("in")) {
                m_lex.next();
                e->op = Op::StrCountIn;
                parseRange(e->a, e->b);
            }
            return e;
        }
        ExprP e = node(t.prefix == '@' ? Op::StrOffset : Op::StrLength);
        e->str = index;
        if (m_lex.peek().is("[")) {
            m_lex.next();
            e->a = parseExpr();
            expect("]");
        } else {
            e->a = node(Op::Int);
            e->a->i = 1;
        }
        return e;
    }

    ExprP parseFor(const Token &forToken)
    {
        // The quantifier.
        Quant quant = Quant::Count;
        ExprP count;
        const Token q = m_lex.peek();
        if (q.isWord("all") || q.isWord("any") || q.isWord("none")) {
            m_lex.next();
            quant = q.isWord("all") ? Quant::All : q.isWord("any") ? Quant::Any : Quant::None;
        } else {
            count = parsePrimary();
            if (m_lex.peek().is("%")) {
                m_lex.next();
                quant = Quant::Percent;
            }
        }
        if (m_lex.peek().isWord("of")) {
            m_lex.next();
            ExprP e = node(Op::ForOf);
            e->quant = quant;
            e->count = count;
            if (!parseSet(e->set, false))
                throw CompileError{forToken.offset, forToken.length, tr("\"for ... of\" needs strings.")};
            expect(":");
            expect("(");
            ++m_forOfDepth;
            e->a = parseExpr();
            --m_forOfDepth;
            expect(")");
            return e;
        }
        const Token var = expectIdent();
        if (m_lex.peek().is(","))
            throw CompileError{var.offset, var.length, tr("Loops over several variables (dictionaries of modules) are not supported.")};
        expectWord("in");
        ExprP e = node(Op::ForIn);
        e->quant = quant;
        e->count = count;
        expect("(");
        ExprP first = parseExpr();
        if (m_lex.peek().is("..")) {
            m_lex.next();
            e->a = first;
            e->b = parseExpr();
        } else {
            e->list.push_back(first);
            while (m_lex.peek().is(",")) {
                m_lex.next();
                e->list.push_back(parseExpr());
            }
        }
        expect(")");
        expect(":");
        expect("(");
        e->var = int(m_vars.size());
        m_vars.push_back(QString::fromLatin1(var.text));
        m_maxSlots = std::max(m_maxSlots, int(m_vars.size()));
        e->c = parseExpr();
        m_vars.pop_back();
        expect(")");
        return e;
    }

    // ---- modules
    ExprP parseModule(const Token &moduleToken)
    {
        const QString module = QString::fromLatin1(moduleToken.text);
        QString path = module;
        ExprP index;
        std::vector<ExprP> args;
        bool called = false;
        qint64 end = moduleToken.offset + moduleToken.length;
        for (;;) {
            const Token t = m_lex.peek();
            if (t.is(".")) {
                m_lex.next();
                const Token part = m_lex.next();
                if (part.type != Token::Type::Ident)
                    throw CompileError{part.offset, part.length, tr("A name is expected here.")};
                path += QLatin1Char('.') + QString::fromLatin1(part.text);
                end = part.offset + part.length;
            } else if (t.is("[") && !called) {
                m_lex.next();
                if (index)
                    throw CompileError{t.offset, t.length, tr("Unexpected \"%1\".").arg(QStringLiteral("["))};
                index = parseExpr();
                path += QStringLiteral("[]");
                end = expect("]").offset + 1;
            } else if (t.is("(") && !called) {
                m_lex.next();
                called = true;
                if (!m_lex.peek().is(")")) {
                    args.push_back(parseExpr());
                    while (m_lex.peek().is(",")) {
                        m_lex.next();
                        args.push_back(parseExpr());
                    }
                }
                end = expect(")").offset + 1;
            } else {
                break;
            }
        }
        const qint64 length = end - moduleToken.offset;
        ExprP e = node(Op::Module);
        e->list = std::move(args);
        e->a = index;
        if (!resolveModule(path, called, int(e->list.size()), e)) {
            const CompileError error{moduleToken.offset, length, tr("%1 is not supported by w+'s YARA subset.").arg(path + (called ? QStringLiteral("()") : QString()))};
            if (module != QLatin1String("pe") && module != QLatin1String("math") && module != QLatin1String("hash"))
                throw CompileError{moduleToken.offset, length, tr("The module \"%1\" is not supported.").arg(module)};
            throw error;
        }
        return e;
    }

    bool resolveModule(const QString &path, bool called, int argc, const ExprP &e)
    {
        struct Function
        {
            const char *path;
            Fn fn;
            int minArgs;
            int maxArgs;
        };
        static const Function functions[] = {
            {"math.entropy", Fn::MathEntropy, 1, 2},       {"math.mean", Fn::MathMean, 1, 2},
            {"math.deviation", Fn::MathDeviation, 2, 3},   {"math.count", Fn::MathCount, 1, 3},
            {"math.percentage", Fn::MathPercentage, 1, 3}, {"math.min", Fn::MathMin, 2, 2},
            {"math.max", Fn::MathMax, 2, 2},               {"math.abs", Fn::MathAbs, 1, 1},
            {"math.to_number", Fn::MathToNumber, 1, 1},    {"math.in_range", Fn::MathInRange, 3, 3},
            {"hash.md5", Fn::HashMd5, 1, 2},               {"hash.sha1", Fn::HashSha1, 1, 2},
            {"hash.sha256", Fn::HashSha256, 1, 2},         {"hash.crc32", Fn::HashCrc32, 1, 2},
            {"hash.checksum32", Fn::HashChecksum32, 1, 2}, {"pe.is_dll", Fn::PeIsDll, 0, 0},
            {"pe.is_32bit", Fn::PeIs32, 0, 0},             {"pe.is_64bit", Fn::PeIs64, 0, 0},
        };
        struct Field
        {
            const char *path;
            Fn fn;
        };
        static const Field fields[] = {
            {"pe.is_pe", Fn::PeIsPe},
            {"pe.machine", Fn::PeMachine},
            {"pe.number_of_sections", Fn::PeNumberOfSections},
            {"pe.timestamp", Fn::PeTimestamp},
            {"pe.entry_point", Fn::PeEntryPoint},
            {"pe.entry_point_raw", Fn::PeEntryPointRaw},
            {"pe.image_base", Fn::PeImageBase},
            {"pe.characteristics", Fn::PeCharacteristics},
            {"pe.subsystem", Fn::PeSubsystem},
            {"pe.dll_characteristics", Fn::PeDllCharacteristics},
            {"pe.size_of_image", Fn::PeSizeOfImage},
            {"pe.sections[].name", Fn::PeSectionName},
            {"pe.sections[].virtual_address", Fn::PeSectionVirtualAddress},
            {"pe.sections[].virtual_size", Fn::PeSectionVirtualSize},
            {"pe.sections[].raw_data_offset", Fn::PeSectionRawOffset},
            {"pe.sections[].raw_data_size", Fn::PeSectionRawSize},
            {"pe.sections[].characteristics", Fn::PeSectionCharacteristics},
        };
        static const QHash<QString, qint64> constants = {
            {QStringLiteral("pe.MACHINE_I386"), 0x14c},
            {QStringLiteral("pe.MACHINE_AMD64"), 0x8664},
            {QStringLiteral("pe.MACHINE_ARM"), 0x1c0},
            {QStringLiteral("pe.MACHINE_ARMNT"), 0x1c4},
            {QStringLiteral("pe.MACHINE_ARM64"), 0xaa64},
            {QStringLiteral("pe.MACHINE_IA64"), 0x200},
            {QStringLiteral("pe.RELOCS_STRIPPED"), 0x1},
            {QStringLiteral("pe.EXECUTABLE_IMAGE"), 0x2},
            {QStringLiteral("pe.LARGE_ADDRESS_AWARE"), 0x20},
            {QStringLiteral("pe.MACHINE_32BIT"), 0x100},
            {QStringLiteral("pe.SYSTEM"), 0x1000},
            {QStringLiteral("pe.DLL"), 0x2000},
            {QStringLiteral("pe.SUBSYSTEM_NATIVE"), 1},
            {QStringLiteral("pe.SUBSYSTEM_WINDOWS_GUI"), 2},
            {QStringLiteral("pe.SUBSYSTEM_WINDOWS_CUI"), 3},
            {QStringLiteral("pe.SUBSYSTEM_EFI_APPLICATION"), 10},
            {QStringLiteral("pe.DYNAMIC_BASE"), 0x40},
            {QStringLiteral("pe.NX_COMPAT"), 0x100},
            {QStringLiteral("pe.GUARD_CF"), 0x4000},
            {QStringLiteral("pe.SECTION_CNT_CODE"), 0x20},
            {QStringLiteral("pe.SECTION_CNT_INITIALIZED_DATA"), 0x40},
            {QStringLiteral("pe.SECTION_CNT_UNINITIALIZED_DATA"), 0x80},
            {QStringLiteral("pe.SECTION_MEM_EXECUTE"), 0x20000000},
            {QStringLiteral("pe.SECTION_MEM_READ"), 0x40000000},
            {QStringLiteral("pe.SECTION_MEM_WRITE"), qint64(0x80000000)},
        };
        if (called) {
            for (const Function &f : functions) {
                if (path == QLatin1String(f.path)) {
                    if (argc < f.minArgs || argc > f.maxArgs)
                        return false;
                    e->fn = f.fn;
                    return true;
                }
            }
            return false;
        }
        for (const Field &f : fields) {
            if (path == QLatin1String(f.path)) {
                e->fn = f.fn;
                return true;
            }
        }
        if (const auto it = constants.constFind(path); it != constants.cend()) {
            e->fn = Fn::Constant;
            e->i = *it;
            return true;
        }
        return false;
    }

    Lexer m_lex;
    Rules &m_rules;
    QHash<QString, int> &m_ruleIndex;
    QSet<QString> &m_allRuleNames;
    ModuleSet &m_modules;
    QList<Problem> &m_problems;
    const IncludeReader &m_include;
    int m_depth = 0;
    int m_nesting = 0; // Nesting
    StackBudget m_stack; // from where compiling started
    int m_ruleCount = 0;
    Rule *m_current = nullptr;
    QHash<QString, int> m_stringIndex;
    std::vector<QString> m_vars;
    int m_maxSlots = 0;
    int m_forOfDepth = 0;
    qint64 m_hexPos = 0;
    char m_hexClosedBy = 0;
};

// ---------------------------------------------------------------- matching

struct Window
{
    const uchar *data = nullptr;
    qint64 size = 0;    // bytes in the window
    qint64 base = 0;    // file offset of data[0]
    qint64 ownFrom = 0; // window offsets where matches may start
    qint64 ownTo = 0;
};

bool fullwordAt(const Window &w, qint64 start, qint64 length, bool wide)
{
    const qint64 before = start - (wide ? 2 : 1);
    if (before >= 0 && isAlnum(w.data[before]))
        return false;
    const qint64 after = start + length;
    return after >= w.size || !isAlnum(w.data[after]);
}

template<typename Found>
void findLiteral(const Window &w, const Literal &lit, Found found)
{
    const qint64 n = lit.bytes.size();
    const auto *b = reinterpret_cast<const uchar *>(lit.bytes.constData());
    const auto *m = reinterpret_cast<const uchar *>(lit.masks.constData());
    const qint64 last = std::min(w.ownTo, w.size - n + 1);
    if (lit.xorScan) {
        for (qint64 i = w.ownFrom; i < last; ++i) {
            const int key = w.data[i] ^ b[0];
            if (key < lit.xorMin || key > lit.xorMax)
                continue;
            qint64 k = 1;
            while (k < n && (w.data[i + k] ^ key) == b[k])
                ++k;
            if (k == n && !found(i, n))
                return;
        }
        return;
    }
    if (m[0] == 0xFF) {
        qint64 i = w.ownFrom;
        while (i < last) {
            const void *hit = std::memchr(w.data + i, b[0], size_t(last - i));
            if (!hit)
                return;
            i = static_cast<const uchar *>(hit) - w.data;
            qint64 k = 1;
            while (k < n && (w.data[i + k] & m[k]) == b[k])
                ++k;
            if (k == n && !found(i, n))
                return;
            ++i;
        }
        return;
    }
    for (qint64 i = w.ownFrom; i < last; ++i) {
        qint64 k = 0;
        while (k < n && (w.data[i + k] & m[k]) == b[k])
            ++k;
        if (k == n && !found(i, n))
            return;
    }
}

struct HexMatcher
{
    const Window &w;
    qint64 start = 0;
    qint64 steps = 0;

    struct Cont
    {
        const HexSeq *seq;
        size_t i;
        const Cont *next;
    };

    bool match(const HexSeq *seq, size_t i, qint64 pos, const Cont *cont, qint64 &end)
    {
        for (;;) {
            if (++steps > 200000 || pos - start > kMaxMatchLength)
                return false;
            if (i == seq->size()) {
                if (!cont) {
                    end = pos;
                    return true;
                }
                seq = cont->seq;
                i = cont->i;
                cont = cont->next;
                continue;
            }
            const HexElem &e = (*seq)[i];
            if (e.kind == HexElem::Kind::Byte) {
                if (pos >= w.size)
                    return false;
                const bool equal = (w.data[pos] & e.mask) == e.value;
                if (equal == e.negate)
                    return false;
                ++pos;
                ++i;
                continue;
            }
            if (e.kind == HexElem::Kind::Jump) {
                const qint64 max = e.max < 0 ? kMaxMatchLength : e.max;
                for (qint64 j = e.min; j <= max && pos + j <= w.size; ++j) {
                    if (match(seq, i + 1, pos + j, cont, end))
                        return true;
                }
                return false;
            }
            const Cont after{seq, i + 1, cont};
            for (const HexSeq &alt : e.alts) {
                if (match(&alt, 0, pos, &after, end))
                    return true;
            }
            return false;
        }
    }
};

template<typename Found>
void findHex(const Window &w, const HexSeq &seq, Found found)
{
    const HexElem &first = seq.front();
    const bool anchor = first.kind == HexElem::Kind::Byte && first.mask == 0xFF && !first.negate;
    for (qint64 i = w.ownFrom; i < w.ownTo; ++i) {
        if (anchor) {
            const void *hit = std::memchr(w.data + i, first.value, size_t(w.ownTo - i));
            if (!hit)
                return;
            i = static_cast<const uchar *>(hit) - w.data;
        }
        HexMatcher matcher{w, i};
        qint64 end = 0;
        if (matcher.match(&seq, 0, i, nullptr, end) && !found(i, end - i))
            return;
    }
}

template<typename Found>
void findRegex(const Window &w, const StringDef &def, Found found)
{
    if (def.ascii) {
        const QString subject = QString::fromLatin1(reinterpret_cast<const char *>(w.data), w.size);
        qint64 from = w.ownFrom;
        while (from < w.ownTo) {
            const QRegularExpressionMatch m = def.regex.match(subject, from);
            if (!m.hasMatch() || m.capturedStart() >= w.ownTo)
                break;
            const qint64 length = std::min<qint64>(m.capturedLength(), kMaxMatchLength);
            if (length > 0 && !found(m.capturedStart(), length, false))
                return;
            from = m.capturedStart() + 1;
        }
    }
    if (def.wide) {
        for (qint64 align = 0; align < 2; ++align) {
            QString subject;
            subject.resize((w.size - align) / 2);
            for (qint64 k = 0; k < subject.size(); ++k) {
                const uchar lo = w.data[align + 2 * k];
                const uchar hi = w.data[align + 2 * k + 1];
                subject[k] = QChar(hi == 0 ? char16_t(lo) : char16_t(0xFFFF));
            }
            qint64 from = std::max<qint64>(0, (w.ownFrom - align + 1) / 2);
            while (from < subject.size()) {
                const QRegularExpressionMatch m = def.regex.match(subject, from);
                if (!m.hasMatch())
                    break;
                const qint64 start = align + 2 * m.capturedStart();
                if (start >= w.ownTo)
                    break;
                const qint64 length = std::min<qint64>(2 * m.capturedLength(), kMaxMatchLength);
                if (length > 0 && start >= w.ownFrom && !found(start, length, true))
                    return;
                from = m.capturedStart() + 1;
            }
        }
    }
}

// ---------------------------------------------------------------- evaluation

struct Value
{
    enum class Type { Undefined, Int, Float, String };
    Type type = Type::Undefined;
    qint64 i = 0;
    double f = 0;
    QByteArray s;

    static Value integer(qint64 v)
    {
        Value r;
        r.type = Type::Int;
        r.i = v;
        return r;
    }
    static Value real(double v)
    {
        Value r;
        r.type = Type::Float;
        r.f = v;
        return r;
    }
    static Value string(QByteArray v)
    {
        Value r;
        r.type = Type::String;
        r.s = std::move(v);
        return r;
    }
    bool undefined() const { return type == Type::Undefined; }
    bool numeric() const { return type == Type::Int || type == Type::Float; }
    double asDouble() const { return type == Type::Float ? f : double(i); }
    bool truth() const
    {
        switch (type) {
        case Type::Undefined: return false;
        case Type::Int: return i != 0;
        case Type::Float: return f != 0;
        case Type::String: return !s.isEmpty();
        }
        return false;
    }
};

struct PeSection
{
    QByteArray name;
    quint32 virtualAddress = 0;
    quint32 virtualSize = 0;
    quint32 rawOffset = 0;
    quint32 rawSize = 0;
    quint32 characteristics = 0;
};

struct PeInfo
{
    bool isPe = false;
    quint16 machine = 0;
    quint32 timestamp = 0;
    quint16 characteristics = 0;
    quint16 magic = 0;
    quint32 entryRva = 0;
    std::optional<qint64> entryOffset;
    quint64 imageBase = 0;
    quint16 subsystem = 0;
    quint16 dllCharacteristics = 0;
    quint32 sizeOfImage = 0;
    std::vector<PeSection> sections;
};

quint32 le32(const QByteArray &b, qsizetype at)
{
    if (at < 0 || at + 4 > b.size())
        return 0;
    return quint32(uchar(b[at])) | quint32(uchar(b[at + 1])) << 8 | quint32(uchar(b[at + 2])) << 16 | quint32(uchar(b[at + 3])) << 24;
}

quint16 le16(const QByteArray &b, qsizetype at)
{
    if (at < 0 || at + 2 > b.size())
        return 0;
    return quint16(uchar(b[at]) | uchar(b[at + 1]) << 8);
}

PeInfo readPe(const Reader &read, qint64 size)
{
    PeInfo pe;
    const QByteArray dos = read(0, 64);
    if (dos.size() < 64 || dos[0] != 'M' || dos[1] != 'Z')
        return pe;
    const qint64 peAt = le32(dos, 0x3C);
    if (peAt <= 0 || peAt + 24 > size)
        return pe;
    const QByteArray head = read(peAt, 24 + 240);
    if (head.size() < 24 || !head.startsWith(QByteArray("PE\0\0", 4)))
        return pe;
    pe.isPe = true;
    pe.machine = le16(head, 4);
    const int sectionCount = le16(head, 6);
    pe.timestamp = le32(head, 8);
    const int optionalSize = le16(head, 20);
    pe.characteristics = le16(head, 22);
    const qsizetype opt = 24;
    pe.magic = le16(head, opt);
    pe.entryRva = le32(head, opt + 16);
    const bool plus = pe.magic == 0x20b;
    pe.imageBase = plus ? (quint64(le32(head, opt + 24)) | quint64(le32(head, opt + 28)) << 32) : le32(head, opt + 28);
    pe.sizeOfImage = le32(head, opt + 56);
    const quint32 sizeOfHeaders = le32(head, opt + 60);
    pe.subsystem = le16(head, opt + 68);
    pe.dllCharacteristics = le16(head, opt + 70);
    const qint64 sectionsAt = peAt + 24 + optionalSize;
    const QByteArray table = read(sectionsAt, qint64(std::min(sectionCount, 96)) * 40);
    for (int i = 0; i < std::min(sectionCount, 96) && (i + 1) * 40 <= table.size(); ++i) {
        const qsizetype at = qsizetype(i) * 40;
        PeSection s;
        s.name = table.mid(at, 8);
        if (const qsizetype zero = s.name.indexOf('\0'); zero >= 0)
            s.name.truncate(zero);
        s.virtualSize = le32(table, at + 8);
        s.virtualAddress = le32(table, at + 12);
        s.rawSize = le32(table, at + 16);
        s.rawOffset = le32(table, at + 20);
        s.characteristics = le32(table, at + 36);
        pe.sections.push_back(s);
    }
    if (pe.entryRva < sizeOfHeaders) {
        pe.entryOffset = pe.entryRva;
    } else {
        for (const PeSection &s : pe.sections) {
            const quint32 extent = std::max(s.virtualSize, s.rawSize);
            if (pe.entryRva >= s.virtualAddress && pe.entryRva < s.virtualAddress + extent) {
                const quint32 delta = pe.entryRva - s.virtualAddress;
                if (delta < s.rawSize)
                    pe.entryOffset = qint64(s.rawOffset) + delta;
                break;
            }
        }
    }
    return pe;
}

quint32 crc32Table(int n)
{
    quint32 c = quint32(n);
    for (int k = 0; k < 8; ++k)
        c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    return c;
}

class Evaluator
{
public:
    Evaluator(const Rules &rules, const Reader &read, qint64 size, const std::vector<std::vector<std::vector<Match>>> &matches)
        : m_rules(rules), m_read(read), m_size(size), m_matches(matches), m_results(rules.rules.size(), -1)
    {
    }

    bool ruleMatches(int index)
    {
        if (m_results[size_t(index)] < 0) {
            const Rule &rule = m_rules.rules[size_t(index)];
            m_rule = index;
            m_slots.assign(size_t(rule.slotCount), Value());
            m_current.clear();
            m_results[size_t(index)] = eval(*rule.condition).truth() ? 1 : 0;
        }
        return m_results[size_t(index)] == 1;
    }
    void setResult(int index, bool matched) { m_results[size_t(index)] = matched ? 1 : 0; }

private:
    const std::vector<Match> &matchesOf(int str) const
    {
        const int s = str < 0 ? m_current.back() : str;
        return m_matches[size_t(m_rule)][size_t(s)];
    }

    // Reads up to `length` bytes in pieces; false when the range is outside the data.
    bool forRange(qint64 offset, qint64 length, const std::function<void(const QByteArray &)> &piece) const
    {
        if (offset < 0 || length < 0 || offset > m_size)
            return false;
        length = std::min(length, m_size - offset);
        constexpr qint64 kPiece = 4 * 1024 * 1024;
        for (qint64 at = offset; at < offset + length; at += kPiece)
            piece(m_read(at, std::min(kPiece, offset + length - at)));
        return true;
    }

    const PeInfo &pe()
    {
        if (!m_pe)
            m_pe = readPe(m_read, m_size);
        return *m_pe;
    }

    std::optional<bool> quantified(const Expr &e, qint64 satisfied, qint64 total)
    {
        switch (e.quant) {
        case Quant::All: return satisfied == total;
        case Quant::Any: return satisfied >= 1;
        case Quant::None: return satisfied == 0;
        case Quant::Count: {
            const Value n = eval(*e.count);
            if (n.type != Value::Type::Int)
                return std::nullopt;
            return satisfied >= n.i;
        }
        case Quant::Percent: {
            const Value n = eval(*e.count);
            if (n.type != Value::Type::Int)
                return std::nullopt;
            return satisfied * 100 >= n.i * total;
        }
        }
        return std::nullopt;
    }

    static Value boolean(bool b) { return Value::integer(b ? 1 : 0); }

    Value compare(Op op, const Value &a, const Value &b)
    {
        if (a.undefined() || b.undefined())
            return {};
        int order = 0;
        if (a.type == Value::Type::String && b.type == Value::Type::String) {
            order = a.s < b.s ? -1 : a.s == b.s ? 0 : 1;
        } else if (a.numeric() && b.numeric()) {
            if (a.type == Value::Type::Int && b.type == Value::Type::Int)
                order = a.i < b.i ? -1 : a.i == b.i ? 0 : 1;
            else
                order = a.asDouble() < b.asDouble() ? -1 : a.asDouble() == b.asDouble() ? 0 : 1;
        } else {
            return {};
        }
        switch (op) {
        case Op::Lt: return boolean(order < 0);
        case Op::Le: return boolean(order <= 0);
        case Op::Gt: return boolean(order > 0);
        case Op::Ge: return boolean(order >= 0);
        case Op::Eq: return boolean(order == 0);
        default: return boolean(order != 0);
        }
    }

    Value arithmetic(Op op, const Value &a, const Value &b)
    {
        if (!a.numeric() || !b.numeric())
            return {};
        if (a.type == Value::Type::Int && b.type == Value::Type::Int) {
            const quint64 x = quint64(a.i);
            const quint64 y = quint64(b.i);
            switch (op) {
            case Op::Add: return Value::integer(qint64(x + y));
            case Op::Sub: return Value::integer(qint64(x - y));
            case Op::Mul: return Value::integer(qint64(x * y));
            case Op::Div:
                if (b.i == 0 || (a.i == std::numeric_limits<qint64>::min() && b.i == -1))
                    return {};
                return Value::integer(a.i / b.i);
            case Op::Mod:
                if (b.i == 0 || b.i == -1)
                    return b.i == -1 ? Value::integer(0) : Value();
                return Value::integer(a.i % b.i);
            case Op::Shl: return Value::integer(b.i < 0 ? 0 : b.i >= 64 ? 0 : qint64(x << b.i));
            case Op::Shr: return Value::integer(b.i < 0 ? 0 : b.i >= 64 ? 0 : qint64(x >> b.i));
            case Op::BitAnd: return Value::integer(a.i & b.i);
            case Op::BitOr: return Value::integer(a.i | b.i);
            case Op::BitXor: return Value::integer(a.i ^ b.i);
            default: return {};
            }
        }
        const double x = a.asDouble();
        const double y = b.asDouble();
        switch (op) {
        case Op::Add: return Value::real(x + y);
        case Op::Sub: return Value::real(x - y);
        case Op::Mul: return Value::real(x * y);
        case Op::Div: return y == 0 ? Value() : Value::real(x / y);
        default: return {}; // bit operations need integers
        }
    }

    Value stringOp(Op op, const Value &a, const Value &b)
    {
        if (a.type != Value::Type::String || b.type != Value::Type::String)
            return {};
        const bool fold = op == Op::IContains || op == Op::IStartsWith || op == Op::IEndsWith || op == Op::IEquals;
        const QByteArray x = fold ? a.s.toLower() : a.s;
        const QByteArray y = fold ? b.s.toLower() : b.s;
        switch (op) {
        case Op::Contains:
        case Op::IContains: return boolean(x.contains(y));
        case Op::StartsWith:
        case Op::IStartsWith: return boolean(x.startsWith(y));
        case Op::EndsWith:
        case Op::IEndsWith: return boolean(x.endsWith(y));
        default: return boolean(x == y);
        }
    }

    // The range [offset, offset+size) or the string argument of math./hash. functions.
    std::optional<QByteArray> dataArgument(const Expr &e, size_t first, qint64 cap)
    {
        if (e.list.size() == first + 1) {
            const Value v = eval(*e.list[first]);
            if (v.type != Value::Type::String)
                return std::nullopt;
            return v.s;
        }
        const Value offset = eval(*e.list[first]);
        const Value length = eval(*e.list[first + 1]);
        if (offset.type != Value::Type::Int || length.type != Value::Type::Int || offset.i < 0 || length.i < 0 || offset.i > m_size)
            return std::nullopt;
        if (std::min(length.i, m_size - offset.i) > cap)
            return std::nullopt;
        return m_read(offset.i, std::min(length.i, m_size - offset.i));
    }

    Value hashOf(const Expr &e)
    {
        // Ranges are hashed in pieces, strings at once.
        QByteArray single;
        qint64 offset = 0;
        qint64 length = 0;
        bool isString = e.list.size() == 1;
        if (isString) {
            const Value v = eval(*e.list[0]);
            if (v.type != Value::Type::String)
                return {};
            single = v.s;
        } else {
            const Value o = eval(*e.list[0]);
            const Value l = eval(*e.list[1]);
            if (o.type != Value::Type::Int || l.type != Value::Type::Int || o.i < 0 || l.i < 0 || o.i > m_size)
                return {};
            offset = o.i;
            length = l.i;
        }
        std::optional<QCryptographicHash> hash;
        if (e.fn == Fn::HashMd5)
            hash.emplace(QCryptographicHash::Md5);
        else if (e.fn == Fn::HashSha1)
            hash.emplace(QCryptographicHash::Sha1);
        else if (e.fn == Fn::HashSha256)
            hash.emplace(QCryptographicHash::Sha256);
        quint32 crc = 0xFFFFFFFFu;
        quint32 sum = 0;
        static const auto table = [] {
            std::array<quint32, 256> t{};
            for (int n = 0; n < 256; ++n)
                t[size_t(n)] = crc32Table(n);
            return t;
        }();
        const auto add = [&](const QByteArray &bytes) {
            if (hash)
                hash->addData(bytes);
            else if (e.fn == Fn::HashCrc32)
                for (char c : bytes)
                    crc = table[(crc ^ uchar(c)) & 0xFF] ^ (crc >> 8);
            else
                for (char c : bytes)
                    sum += uchar(c);
        };
        if (isString)
            add(single);
        else
            forRange(offset, length, add);
        if (hash)
            return Value::string(hash->result().toHex());
        if (e.fn == Fn::HashCrc32)
            return Value::integer(qint64(crc ^ 0xFFFFFFFFu));
        return Value::integer(qint64(sum));
    }

    Value module(const Expr &e)
    {
        switch (e.fn) {
        case Fn::Constant: return Value::integer(e.i);
        case Fn::MathEntropy:
        case Fn::MathMean:
        case Fn::MathDeviation: {
            const auto bytes = dataArgument(e, 0, 256 * 1024 * 1024);
            if (!bytes)
                return {};
            if (e.fn == Fn::MathDeviation) {
                const Value mean = eval(*e.list.back());
                if (!mean.numeric() || bytes->isEmpty())
                    return {};
                double sum = 0;
                for (char c : *bytes)
                    sum += std::fabs(double(uchar(c)) - mean.asDouble());
                return Value::real(sum / double(bytes->size()));
            }
            if (bytes->isEmpty())
                return {};
            std::array<qint64, 256> counts{};
            double total = 0;
            for (char c : *bytes) {
                ++counts[uchar(c)];
                total += uchar(c);
            }
            if (e.fn == Fn::MathMean)
                return Value::real(total / double(bytes->size()));
            double entropy = 0;
            for (qint64 n : counts) {
                if (n == 0)
                    continue;
                const double p = double(n) / double(bytes->size());
                entropy -= p * std::log2(p);
            }
            return Value::real(entropy);
        }
        case Fn::MathCount:
        case Fn::MathPercentage: {
            const Value byte = eval(*e.list[0]);
            if (byte.type != Value::Type::Int || byte.i < 0 || byte.i > 255)
                return {};
            qint64 offset = 0;
            qint64 length = m_size;
            if (e.list.size() == 3) {
                const Value o = eval(*e.list[1]);
                const Value l = eval(*e.list[2]);
                if (o.type != Value::Type::Int || l.type != Value::Type::Int)
                    return {};
                offset = o.i;
                length = l.i;
            } else if (e.list.size() == 2) {
                return {};
            }
            qint64 count = 0;
            qint64 total = 0;
            if (!forRange(offset, length, [&](const QByteArray &bytes) {
                    count += bytes.count(char(byte.i));
                    total += bytes.size();
                }))
                return {};
            if (e.fn == Fn::MathCount)
                return Value::integer(count);
            return total == 0 ? Value() : Value::real(double(count) / double(total));
        }
        case Fn::MathMin:
        case Fn::MathMax: {
            const Value a = eval(*e.list[0]);
            const Value b = eval(*e.list[1]);
            if (a.type != Value::Type::Int || b.type != Value::Type::Int)
                return {};
            const quint64 x = quint64(a.i);
            const quint64 y = quint64(b.i);
            return Value::integer(qint64(e.fn == Fn::MathMin ? std::min(x, y) : std::max(x, y)));
        }
        case Fn::MathAbs: {
            const Value a = eval(*e.list[0]);
            if (a.type == Value::Type::Int)
                return Value::integer(a.i < 0 ? -a.i : a.i);
            if (a.type == Value::Type::Float)
                return Value::real(std::fabs(a.f));
            return {};
        }
        case Fn::MathToNumber: {
            const Value a = eval(*e.list[0]);
            return a.undefined() ? Value() : Value::integer(a.truth() ? 1 : 0);
        }
        case Fn::MathInRange: {
            const Value x = eval(*e.list[0]);
            const Value lo = eval(*e.list[1]);
            const Value hi = eval(*e.list[2]);
            if (!x.numeric() || !lo.numeric() || !hi.numeric())
                return {};
            return boolean(x.asDouble() >= lo.asDouble() && x.asDouble() <= hi.asDouble());
        }
        case Fn::HashMd5:
        case Fn::HashSha1:
        case Fn::HashSha256:
        case Fn::HashCrc32:
        case Fn::HashChecksum32: return hashOf(e);
        default: break;
        }
        // pe
        const PeInfo &p = pe();
        if (e.fn == Fn::PeIsPe)
            return boolean(p.isPe);
        if (!p.isPe)
            return {};
        switch (e.fn) {
        case Fn::PeMachine: return Value::integer(p.machine);
        case Fn::PeNumberOfSections: return Value::integer(qint64(p.sections.size()));
        case Fn::PeTimestamp: return Value::integer(p.timestamp);
        case Fn::PeEntryPoint: return p.entryOffset ? Value::integer(*p.entryOffset) : Value();
        case Fn::PeEntryPointRaw: return Value::integer(p.entryRva);
        case Fn::PeImageBase: return Value::integer(qint64(p.imageBase));
        case Fn::PeCharacteristics: return Value::integer(p.characteristics);
        case Fn::PeSubsystem: return Value::integer(p.subsystem);
        case Fn::PeDllCharacteristics: return Value::integer(p.dllCharacteristics);
        case Fn::PeSizeOfImage: return Value::integer(p.sizeOfImage);
        case Fn::PeIsDll: return boolean(p.characteristics & 0x2000);
        case Fn::PeIs32: return boolean(p.magic == 0x10b);
        case Fn::PeIs64: return boolean(p.magic == 0x20b);
        default: break;
        }
        const Value index = e.a ? eval(*e.a) : Value();
        if (index.type != Value::Type::Int || index.i < 0 || index.i >= qint64(p.sections.size()))
            return {};
        const PeSection &s = p.sections[size_t(index.i)];
        switch (e.fn) {
        case Fn::PeSectionName: return Value::string(s.name);
        case Fn::PeSectionVirtualAddress: return Value::integer(s.virtualAddress);
        case Fn::PeSectionVirtualSize: return Value::integer(s.virtualSize);
        case Fn::PeSectionRawOffset: return Value::integer(s.rawOffset);
        case Fn::PeSectionRawSize: return Value::integer(s.rawSize);
        case Fn::PeSectionCharacteristics: return Value::integer(s.characteristics);
        default: return {};
        }
    }

    // Whether the string has a match satisfying the at/in of `e` (none: any match).
    bool stringSatisfies(int str, const Expr &e)
    {
        const std::vector<Match> &matches = matchesOf(str);
        if (!e.a)
            return !matches.empty();
        if (!e.b) {
            const Value at = eval(*e.a);
            if (at.type != Value::Type::Int)
                return false;
            const auto it = std::lower_bound(matches.begin(), matches.end(), at.i, [](const Match &m, qint64 v) { return m.offset < v; });
            return it != matches.end() && it->offset == at.i;
        }
        const Value lo = eval(*e.a);
        const Value hi = eval(*e.b);
        if (lo.type != Value::Type::Int || hi.type != Value::Type::Int)
            return false;
        const auto it = std::lower_bound(matches.begin(), matches.end(), lo.i, [](const Match &m, qint64 v) { return m.offset < v; });
        return it != matches.end() && it->offset <= hi.i;
    }

    Value eval(const Expr &e)
    {
        switch (e.op) {
        case Op::Int: return Value::integer(e.i);
        case Op::Float: return Value::real(e.f);
        case Op::Str: return Value::string(e.s);
        case Op::Filesize: return Value::integer(m_size);
        case Op::Entrypoint: {
            const PeInfo &p = pe();
            return p.isPe && p.entryOffset ? Value::integer(*p.entryOffset) : Value();
        }
        case Op::StrFound: return boolean(!matchesOf(e.str).empty());
        case Op::StrAt: {
            const Value at = eval(*e.a);
            if (at.type != Value::Type::Int)
                return {};
            const std::vector<Match> &matches = matchesOf(e.str);
            const auto it = std::lower_bound(matches.begin(), matches.end(), at.i, [](const Match &m, qint64 v) { return m.offset < v; });
            return boolean(it != matches.end() && it->offset == at.i);
        }
        case Op::StrIn: {
            const Value lo = eval(*e.a);
            const Value hi = eval(*e.b);
            if (lo.type != Value::Type::Int || hi.type != Value::Type::Int)
                return {};
            const std::vector<Match> &matches = matchesOf(e.str);
            const auto it = std::lower_bound(matches.begin(), matches.end(), lo.i, [](const Match &m, qint64 v) { return m.offset < v; });
            return boolean(it != matches.end() && it->offset <= hi.i);
        }
        case Op::StrCount: return Value::integer(qint64(matchesOf(e.str).size()));
        case Op::StrCountIn: {
            const Value lo = eval(*e.a);
            const Value hi = eval(*e.b);
            if (lo.type != Value::Type::Int || hi.type != Value::Type::Int)
                return {};
            const std::vector<Match> &matches = matchesOf(e.str);
            const auto from = std::lower_bound(matches.begin(), matches.end(), lo.i, [](const Match &m, qint64 v) { return m.offset < v; });
            const auto to = std::upper_bound(matches.begin(), matches.end(), hi.i, [](qint64 v, const Match &m) { return v < m.offset; });
            return Value::integer(std::max<qint64>(0, to - from));
        }
        case Op::StrOffset:
        case Op::StrLength: {
            const Value index = eval(*e.a);
            const std::vector<Match> &matches = matchesOf(e.str);
            if (index.type != Value::Type::Int || index.i < 1 || index.i > qint64(matches.size()))
                return {};
            const Match &m = matches[size_t(index.i - 1)];
            return Value::integer(e.op == Op::StrOffset ? m.offset : m.length);
        }
        case Op::Read: {
            const Value at = eval(*e.a);
            if (at.type != Value::Type::Int || at.i < 0 || at.i + e.width > m_size)
                return {};
            const QByteArray bytes = m_read(at.i, e.width);
            if (bytes.size() < e.width)
                return {};
            quint64 v = 0;
            for (int k = 0; k < e.width; ++k) {
                const int index = e.bigEndian ? k : e.width - 1 - k;
                v = (v << 8) | uchar(bytes[index]);
            }
            if (e.isSigned) {
                const int bits = e.width * 8;
                if (v & (quint64(1) << (bits - 1)))
                    v |= ~quint64(0) << bits;
            }
            return Value::integer(qint64(v));
        }
        case Op::Not: {
            const Value a = eval(*e.a);
            return a.undefined() ? Value() : boolean(!a.truth());
        }
        case Op::Defined: return boolean(!eval(*e.a).undefined());
        case Op::Neg: {
            const Value a = eval(*e.a);
            if (a.type == Value::Type::Int)
                return Value::integer(qint64(0 - quint64(a.i)));
            if (a.type == Value::Type::Float)
                return Value::real(-a.f);
            return {};
        }
        case Op::BitNot: {
            const Value a = eval(*e.a);
            return a.type == Value::Type::Int ? Value::integer(~a.i) : Value();
        }
        case Op::And: {
            if (!eval(*e.a).truth())
                return boolean(false);
            return boolean(eval(*e.b).truth());
        }
        case Op::Or: {
            if (eval(*e.a).truth())
                return boolean(true);
            return boolean(eval(*e.b).truth());
        }
        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::Div:
        case Op::Mod:
        case Op::Shl:
        case Op::Shr:
        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor: return arithmetic(e.op, eval(*e.a), eval(*e.b));
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
        case Op::Eq:
        case Op::Ne: return compare(e.op, eval(*e.a), eval(*e.b));
        case Op::Contains:
        case Op::IContains:
        case Op::StartsWith:
        case Op::IStartsWith:
        case Op::EndsWith:
        case Op::IEndsWith:
        case Op::IEquals: return stringOp(e.op, eval(*e.a), eval(*e.b));
        case Op::Matches: {
            const Value a = eval(*e.a);
            if (a.type != Value::Type::String)
                return {};
            return boolean(e.re.match(QString::fromLatin1(a.s)).hasMatch());
        }
        case Op::OfStrings: {
            qint64 satisfied = 0;
            for (int s : e.set)
                satisfied += stringSatisfies(s, e) ? 1 : 0;
            const auto r = quantified(e, satisfied, qint64(e.set.size()));
            return r ? boolean(*r) : Value();
        }
        case Op::OfRules: {
            qint64 satisfied = 0;
            const int self = m_rule;
            const std::vector<Value> savedSlots = m_slots;
            const std::vector<int> current = m_current;
            for (int r : e.set)
                satisfied += ruleMatches(r) ? 1 : 0;
            m_rule = self;
            m_slots = savedSlots;
            m_current = current;
            const auto r = quantified(e, satisfied, qint64(e.set.size()));
            return r ? boolean(*r) : Value();
        }
        case Op::ForOf: {
            qint64 satisfied = 0;
            for (int s : e.set) {
                m_current.push_back(s);
                satisfied += eval(*e.a).truth() ? 1 : 0;
                m_current.pop_back();
            }
            const auto r = quantified(e, satisfied, qint64(e.set.size()));
            return r ? boolean(*r) : Value();
        }
        case Op::ForIn: {
            std::vector<Value> items;
            qint64 lo = 0;
            qint64 hi = -1;
            if (e.a) {
                const Value a = eval(*e.a);
                const Value b = eval(*e.b);
                if (a.type != Value::Type::Int || b.type != Value::Type::Int)
                    return boolean(false);
                lo = a.i;
                hi = b.i;
                if (hi - lo >= 1000000)
                    return {};
            } else {
                for (const ExprP &item : e.list)
                    items.push_back(eval(*item));
            }
            const qint64 total = e.a ? std::max<qint64>(0, hi - lo + 1) : qint64(items.size());
            qint64 satisfied = 0;
            for (qint64 k = 0; k < total; ++k) {
                m_slots[size_t(e.var)] = e.a ? Value::integer(lo + k) : items[size_t(k)];
                satisfied += eval(*e.c).truth() ? 1 : 0;
            }
            const auto r = quantified(e, satisfied, total);
            return r ? boolean(*r) : Value();
        }
        case Op::Var: return m_slots[size_t(e.var)];
        case Op::RuleRef: {
            const int self = m_rule;
            const std::vector<Value> savedSlots = m_slots;
            const std::vector<int> current = m_current;
            const bool matched = ruleMatches(int(e.i));
            m_rule = self;
            m_slots = savedSlots;
            m_current = current;
            return boolean(matched);
        }
        case Op::Module: return module(e);
        }
        return {};
    }

    const Rules &m_rules;
    const Reader &m_read;
    qint64 m_size = 0;
    const std::vector<std::vector<std::vector<Match>>> &m_matches;
    std::vector<int> m_results;
    int m_rule = 0;
    std::vector<Value> m_slots;
    std::vector<int> m_current;
    std::optional<PeInfo> m_pe;
};

} // namespace

// ---------------------------------------------------------------- public functions

CompileResult compile(const QByteArray &source, const IncludeReader &include)
{
    auto rules = std::make_shared<Rules>();
    QHash<QString, int> ruleIndex;
    QSet<QString> allNames;
    ModuleSet modules;
    CompileResult result;
    Parser parser(source, *rules, ruleIndex, allNames, modules, result.problems, include, 0);
    parser.run();
    result.ruleCount = parser.ruleCount();
    result.runnable = int(rules->rules.size());
    std::stable_sort(result.problems.begin(), result.problems.end(), [](const Problem &a, const Problem &b) { return a.offset < b.offset; });
    result.rules = std::move(rules);
    return result;
}

IncludeReader includeFromDirectory(const QString &directory)
{
    return [directory](const QString &name, QString *error) -> std::optional<QByteArray> {
        QFile file(QDir(directory).filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            if (error)
                *error = file.errorString();
            return std::nullopt;
        }
        return file.read(16 * 1024 * 1024);
    };
}

ScanResult scan(const Rules &rules, const Reader &read, qint64 size, const std::atomic_bool *cancelled,
                const std::function<void(int)> &progress)
{
    ScanResult result;
    std::vector<std::vector<std::vector<Match>>> matches(rules.rules.size());
    std::vector<std::vector<char>> truncated(rules.rules.size());
    bool anyStrings = false;
    for (size_t r = 0; r < rules.rules.size(); ++r) {
        matches[r].resize(rules.rules[r].strings.size());
        truncated[r].assign(rules.rules[r].strings.size(), 0);
        anyStrings = anyStrings || !rules.rules[r].strings.empty();
    }
    constexpr qint64 kStep = 8 * 1024 * 1024;
    constexpr qint64 kBefore = 8;
    for (qint64 chunk = 0; anyStrings && chunk < size; chunk += kStep) {
        if (cancelled && *cancelled) {
            result.cancelled = true;
            return result;
        }
        const qint64 windowStart = std::max<qint64>(0, chunk - kBefore);
        const qint64 windowEnd = std::min(size, chunk + kStep + kMaxMatchLength);
        const QByteArray bytes = read(windowStart, windowEnd - windowStart);
        Window w;
        w.data = reinterpret_cast<const uchar *>(bytes.constData());
        w.size = bytes.size();
        w.base = windowStart;
        w.ownFrom = chunk - windowStart;
        w.ownTo = std::min(w.size, std::min(size, chunk + kStep) - windowStart);
        for (size_t r = 0; r < rules.rules.size(); ++r) {
            const Rule &rule = rules.rules[r];
            for (size_t s = 0; s < rule.strings.size(); ++s) {
                const StringDef &def = rule.strings[s];
                std::vector<Match> &found = matches[r][s];
                const auto add = [&](qint64 start, qint64 length, bool wide) {
                    if (def.fullword && !fullwordAt(w, start, length, wide))
                        return true;
                    if (int(found.size()) >= kMaxMatches) {
                        truncated[r][s] = 1;
                        return false;
                    }
                    found.push_back({w.base + start, length});
                    return true;
                };
                if (def.kind == StringDef::Kind::Text) {
                    for (const Literal &lit : def.literals)
                        findLiteral(w, lit, [&](qint64 start, qint64 length) { return add(start, length, lit.wide); });
                } else if (def.kind == StringDef::Kind::Hex) {
                    findHex(w, def.hex, [&](qint64 start, qint64 length) { return add(start, length, false); });
                } else {
                    findRegex(w, def, add);
                }
                if (cancelled && *cancelled) {
                    result.cancelled = true;
                    return result;
                }
            }
        }
        if (progress)
            progress(int(100 * std::min(size, chunk + kStep) / std::max<qint64>(1, size)));
    }
    for (auto &rule : matches) {
        for (auto &list : rule) {
            std::sort(list.begin(), list.end(), [](const Match &a, const Match &b) {
                return a.offset != b.offset ? a.offset < b.offset : a.length < b.length;
            });
            list.erase(std::unique(list.begin(), list.end(), [](const Match &a, const Match &b) {
                           return a.offset == b.offset && a.length == b.length;
                       }),
                       list.end());
        }
    }
    Evaluator evaluator(rules, read, size, matches);
    // Global rules first: when one of them fails, no rule matches.
    bool globalsHold = true;
    for (size_t r = 0; r < rules.rules.size(); ++r) {
        if (rules.rules[r].isGlobal && !evaluator.ruleMatches(int(r)))
            globalsHold = false;
    }
    for (size_t r = 0; r < rules.rules.size(); ++r) {
        const Rule &rule = rules.rules[r];
        const bool matched = globalsHold && evaluator.ruleMatches(int(r));
        if (!globalsHold)
            evaluator.setResult(int(r), false);
        for (size_t s = 0; s < rule.strings.size(); ++s) {
            if (truncated[r][s])
                result.problems << Problem{rule.line, 0, 0,
                                           tr("Rule %1: %2 has more than %L3 matches; only those are counted.")
                                               .arg(rule.name, rule.strings[s].id)
                                               .arg(kMaxMatches),
                                           true};
        }
        if (rule.isPrivate)
            continue;
        RuleResult out;
        out.name = rule.name;
        out.tags = rule.tags;
        out.meta = rule.meta;
        out.line = rule.line;
        out.matched = matched;
        for (size_t s = 0; s < rule.strings.size(); ++s) {
            const StringDef &def = rule.strings[s];
            if (def.isPrivate)
                continue;
            StringResult sr;
            sr.id = def.id;
            sr.truncated = truncated[r][s];
            sr.matches.reserve(qsizetype(matches[r][s].size()));
            for (const Match &m : matches[r][s])
                sr.matches << m;
            out.strings << sr;
        }
        result.rules << out;
    }
    return result;
}

} // namespace wplus::Yara
