// Reformat::pseudoC: decompiled C of Ghidra and IDA.

#include "core/Reformat.h"

#include <QCoreApplication>
#include <QList>

#include <algorithm>
#include <cctype>
#include <vector>

namespace wplus::Reformat {

namespace {

class ReformatCText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::Reformat)
};

// A line read character by character: what is code (not in a string, a character literal or
// a comment), the parenthesis depth there, and the comment state at its end.
struct ScannedLine
{
    std::vector<bool> code;  // per byte
    std::vector<int> depth;  // ( and [ open before the byte
    int opens = 0;           // { in code
    int closes = 0;          // } in code
    bool blockCommentAfter = false;
};

ScannedLine scan(const QByteArray &line, bool inBlockComment)
{
    ScannedLine s;
    s.code.assign(size_t(line.size()), false);
    s.depth.assign(size_t(line.size()), 0);
    int depth = 0;
    char quote = 0;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const char c = line[i];
        s.depth[size_t(i)] = depth;
        if (inBlockComment) {
            if (c == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                inBlockComment = false;
                ++i;
                if (i < line.size())
                    s.depth[size_t(i)] = depth;
            }
            continue;
        }
        if (quote) {
            if (c == '\\')
                ++i;
            else if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/')
            break; // the rest is a comment
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
            inBlockComment = true;
            ++i;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            continue;
        }
        s.code[size_t(i)] = true;
        if (c == '(' || c == '[')
            ++depth;
        else if ((c == ')' || c == ']') && depth > 0)
            --depth;
        else if (c == '{')
            ++s.opens;
        else if (c == '}')
            ++s.closes;
        s.depth[size_t(i)] = c == '(' || c == '[' ? depth - 1 : depth;
    }
    s.blockCommentAfter = inBlockComment;
    return s;
}

// Where a long line may be broken: before a binary operator written with spaces, after ", "
// and after " = ", with the parenthesis depth there (lower is better).
struct Break
{
    qsizetype at; // the next row starts here
    int depth;
};

std::vector<Break> breaks(const QByteArray &line, const ScannedLine &s)
{
    static const char *const operators[] = {" && ", " || ", " == ", " != ", " <= ", " >= ", " << ", " >> ", " + ", " - ",
                                            " * ", " / ", " % ", " | ", " & ", " ^ ", " < ", " > ", " ? ", " : "};
    std::vector<Break> result;
    for (qsizetype i = 1; i + 1 < line.size(); ++i) {
        if (!s.code[size_t(i)])
            continue;
        if (line[i] == ',' && line[i + 1] == ' ') {
            result.push_back({i + 2, s.depth[size_t(i)]});
            continue;
        }
        if (line[i] == ' ' && line[i - 1] == '=' && i >= 2 && line[i - 2] == ' ' && s.depth[size_t(i)] == 0) {
            result.push_back({i + 1, -1}); // after "x = ": the best place
            continue;
        }
        if (line[i] != ' ')
            continue;
        for (const char *op : operators) {
            const qsizetype length = qsizetype(qstrlen(op));
            if (QByteArrayView(line).mid(i, length) == QByteArrayView(op, length)) {
                result.push_back({i + 1, s.depth[size_t(i)]});
                break;
            }
        }
    }
    return result;
}

// Splits `line` (without indentation) into rows of at most `width` bytes where it can.
QList<QByteArray> wrap(const QByteArray &line, const ScannedLine &s, qsizetype width)
{
    QList<QByteArray> rows;
    const std::vector<Break> candidates = breaks(line, s);
    qsizetype start = 0;
    while (line.size() - start > width) {
        const Break *best = nullptr;
        for (const Break &b : candidates) {
            // Rows not too short, except after "x =" (the assignment stays readable).
            if (b.at <= start || (b.depth >= 0 && b.at <= start + width / 3) || b.at > start + width)
                continue;
            if (!best || b.depth < best->depth || (b.depth == best->depth && b.at > best->at))
                best = &b;
        }
        if (!best)
            break;
        rows << line.mid(start, best->at - start).trimmed();
        start = best->at;
    }
    rows << line.mid(start).trimmed();
    return rows;
}

bool startsWithWord(const QByteArray &line, const char *word)
{
    const qsizetype n = qsizetype(qstrlen(word));
    return line.startsWith(word) && (line.size() == n || !(std::isalnum(quint8(line[n])) || line[n] == '_'));
}

// "LAB_00401000:" or "loc_401000:" alone (not "a ? b : c", not "std::x").
bool isLabel(const QByteArray &line)
{
    if (line.isEmpty() || !(std::isalpha(quint8(line[0])) || line[0] == '_'))
        return false;
    qsizetype i = 1;
    while (i < line.size() && (std::isalnum(quint8(line[i])) || line[i] == '_'))
        ++i;
    return i < line.size() && line[i] == ':' && (i + 1 == line.size() || line[i + 1] != ':')
        && line.mid(i + 1).trimmed().isEmpty() && !startsWithWord(line, "default");
}

} // namespace

Result pseudoC(QByteArrayView text, const Options &options)
{
    Result result;
    if (options.style != Style::Pretty) {
        result.error = ReformatCText::tr("Decompiled C can be indented, but not put on one line.");
        return result;
    }
    const QByteArray newline = options.newline;
    QByteArray out;
    out.reserve(text.size() + text.size() / 8);
    int depth = 0;
    bool inBlockComment = false;
    int emptyLines = 0;
    bool openExpression = false;
    qsizetype from = 0;
    while (from < text.size()) {
        qsizetype end = text.indexOf('\n', from);
        if (end < 0)
            end = text.size();
        QByteArray raw = text.mid(from, end - from).toByteArray();
        from = end + 1;
        if (raw.endsWith('\r'))
            raw.chop(1);
        if (inBlockComment) { // inside a comment over several lines: as it was
            const ScannedLine s = scan(raw, true);
            inBlockComment = s.blockCommentAfter;
            while (!raw.isEmpty() && (raw.back() == ' ' || raw.back() == '\t'))
                raw.chop(1);
            out += raw + newline;
            emptyLines = 0;
            continue;
        }
        const QByteArray line = raw.trimmed();
        if (line.isEmpty()) {
            if (!out.isEmpty() && ++emptyLines == 1)
                out += newline;
            continue;
        }
        emptyLines = 0;
        const ScannedLine s = scan(line, false);
        inBlockComment = s.blockCommentAfter;
        int leadingCloses = 0;
        for (qsizetype i = 0; i < line.size() && (line[i] == '}' || line[i] == ' ') && s.code[size_t(i)]; ++i)
            leadingCloses += line[i] == '}' ? 1 : 0;
        int lineDepth = depth - leadingCloses;
        // The rest of an expression from the line before (also one this function wrapped).
        static const char *const leadingOperators[] = {"&& ", "|| ", "+ ", "- ", "* ", "/ ", "% ", "| ", "& ", "^ ", "? ", ": ",
                                                       "== ", "!= ", "<< ", ">> ", "< ", "> ", "<= ", ">= "};
        bool continuation = openExpression;
        for (const char *op : leadingOperators)
            continuation = continuation || line.startsWith(op);
        if (line.startsWith('#'))
            lineDepth = 0; // the preprocessor
        else if (!continuation && leadingCloses == 0
                 && (startsWithWord(line, "case") || startsWithWord(line, "default") || isLabel(line)))
            lineDepth = depth - 1; // as Ghidra writes them
        lineDepth = std::max(0, lineDepth);
        const QByteArray indent = options.indent.repeated(lineDepth);
        const QByteArray more = indent + options.indent + options.indent;
        const QList<QByteArray> rows = wrap(line, s, std::max<qsizetype>(40, options.width - more.size()));
        for (qsizetype r = 0; r < rows.size(); ++r)
            out += (r == 0 && !continuation ? indent : more) + rows[r] + newline;
        depth = std::max(0, depth + s.opens - s.closes);
        // Does the line leave an expression open ("x =", "f(a,", "a +")?
        openExpression = false;
        for (qsizetype i = line.size() - 1; i >= 0; --i) {
            if (!s.code[size_t(i)] || line[i] == ' ' || line[i] == '\t')
                continue;
            openExpression = QByteArrayView("=,(+-*/%|&^<>?").contains(line[i]) && !line.startsWith('#');
            break;
        }
    }
    // No empty lines at the end; a final line break only if the text had one.
    while (out.endsWith(newline + newline))
        out.chop(newline.size());
    if (!text.endsWith('\n') && out.endsWith(newline))
        out.chop(newline.size());
    result.ok = true;
    result.text = out;
    return result;
}

} // namespace wplus::Reformat
