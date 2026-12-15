#include "MarkdownPlugin.h"
#include "MarkdownEmoji.h"

#include "MarkdownHtml.h"
#include "MarkdownTable.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>

namespace wplus {

namespace {

bool isBlank(char c)
{
    return c == ' ' || c == '\t';
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isWordChar(char c)
{
    return isDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || quint8(c) >= 0x80;
}

qsizetype skipBlanks(QByteArrayView line, qsizetype i)
{
    while (i < line.size() && isBlank(line[i]))
        ++i;
    return i;
}

qsizetype trimEnd(QByteArrayView line)
{
    qsizetype end = line.size();
    while (end > 0 && (isBlank(line[end - 1]) || line[end - 1] == '\r' || line[end - 1] == '\n'))
        --end;
    return end;
}

// The cells of a table row ("| a | b |" -> "a", "b"), as [start, end) inside the line, trimmed.
// "\|" does not split.
std::vector<std::pair<qsizetype, qsizetype>> tableCells(QByteArrayView line)
{
    std::vector<std::pair<qsizetype, qsizetype>> cells;
    qsizetype i = skipBlanks(line, 0);
    const qsizetype end = trimEnd(line);
    if (i < end && line[i] == '|')
        ++i;
    qsizetype cellStart = i;
    bool code = false;
    for (qsizetype k = i; k <= end; ++k) {
        const bool atEnd = k == end;
        if (!atEnd && line[k] == '`')
            code = !code;
        if (!atEnd && line[k] == '\\') {
            ++k;
            continue;
        }
        if (atEnd || (line[k] == '|' && !code)) {
            if (atEnd && k == cellStart && !cells.empty())
                break; // "| a | b |": nothing after the last pipe
            qsizetype a = skipBlanks(line, cellStart);
            qsizetype b = k;
            while (b > a && isBlank(line[b - 1]))
                --b;
            cells.emplace_back(a, b);
            cellStart = k + 1;
        }
    }
    return cells;
}

// "|:---|:--:|---:|": the alignments (0 left, 1 center, 2 right), or empty if it is no
// separator row.
std::vector<quint8> tableSeparator(QByteArrayView line)
{
    std::vector<quint8> alignments;
    if (!line.contains('-'))
        return {};
    for (const auto &[a, b] : tableCells(line)) {
        const QByteArrayView cell = line.sliced(a, b - a);
        if (cell.isEmpty())
            return {};
        for (char c : cell)
            if (c != '-' && c != ':')
                return {};
        const bool left = cell.startsWith(':');
        const bool right = cell.endsWith(':');
        alignments.push_back(left && right ? 1 : right ? 2 : 0);
    }
    return alignments;
}

// Characters (not bytes) of UTF-8 text.
int characters(QByteArrayView text)
{
    int count = 0;
    for (char c : text)
        count += (quint8(c) & 0xC0) != 0x80;
    return count;
}

// "<details>" / "<details open>" at `i`: the end of the tag, or -1.
qsizetype detailsTagEnd(QByteArrayView line, qsizetype i)
{
    const QByteArrayView rest = line.sliced(i);
    if (rest.size() < 9 || rest.first(8).compare("<details", Qt::CaseInsensitive) != 0 || (rest[8] != '>' && !isBlank(rest[8])))
        return -1;
    const qsizetype close = rest.indexOf('>');
    return close > 0 ? i + close + 1 : -1;
}

// Where "<!--" opens a comment that does not close on its line, or -1. Not inside `code`.
qsizetype openCommentAt(QByteArrayView line)
{
    for (qsizetype at = line.indexOf("<!--"); at >= 0; at = line.indexOf("<!--", at + 4)) {
        if (line.first(at).count('`') % 2 != 0)
            continue;
        const qsizetype close = line.indexOf("-->", at + 4);
        if (close < 0)
            return at;
        at = close; // a comment that closes: look after it
    }
    return -1;
}

// ``` or ~~~ (at least three) at `i`: its length, or 0.
// GitHub's alerts: "> [!NOTE]" alone on the first line of a quote. Returns the
// type (0 note, 1 tip, 2 important, 3 warning, 4 caution) or -1; `i` is after the "> ".
int alertAt(QByteArrayView line, qsizetype i)
{
    static const char *const names[] = {"NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"};
    const qsizetype end = trimEnd(line);
    if (end - i < 4 || line[i] != '[' || line[i + 1] != '!' || line[end - 1] != ']')
        return -1;
    const QByteArrayView word = line.sliced(i + 2, end - 1 - (i + 2));
    for (int type = 0; type < 5; ++type) {
        if (word.compare(names[type], Qt::CaseInsensitive) == 0)
            return type;
    }
    return -1;
}

// The colors of an alert's box: background and border (GitHub's).
std::pair<QColor, QColor> alertColors(int type)
{
    static const std::pair<QRgb, QRgb> colors[] = {
        {0xDDF4FF, 0x54AEFF}, // note: blue
        {0xDAFBE1, 0x4AC26B}, // tip: green
        {0xFBEFFF, 0xC297FF}, // important: purple
        {0xFFF8C5, 0xD4A72C}, // warning: yellow
        {0xFFEBE9, 0xFF8182}, // caution: red
    };
    return {QColor::fromRgb(colors[type].first), QColor::fromRgb(colors[type].second)};
}

qsizetype fenceAt(QByteArrayView line, qsizetype i)
{
    if (i >= line.size() || (line[i] != '`' && line[i] != '~'))
        return 0;
    qsizetype n = i;
    while (n < line.size() && line[n] == line[i])
        ++n;
    return n - i >= 3 ? n - i : 0;
}

// "# Title": the heading level (1-6) and where its text starts, or level 0.
std::pair<int, qsizetype> headingAt(QByteArrayView line, qsizetype i)
{
    qsizetype n = i;
    while (n < line.size() && line[n] == '#' && n - i < 7)
        ++n;
    const qsizetype level = n - i;
    if (level < 1 || level > 6 || (n < line.size() && !isBlank(line[n]) && line[n] != '\r'))
        return {0, 0};
    return {int(level), skipBlanks(line, n)};
}

// ---, ***, ___ (three or more, spaces allowed): a horizontal rule.
bool isRule(QByteArrayView line, qsizetype i)
{
    if (i >= line.size() || (line[i] != '-' && line[i] != '*' && line[i] != '_'))
        return false;
    int count = 0;
    for (qsizetype n = i; n < trimEnd(line); ++n) {
        if (line[n] == line[i])
            ++count;
        else if (!isBlank(line[n]))
            return false;
    }
    return count >= 3;
}

// A setext underline: === (level 1) or --- (level 2), or 0.
int setextLevel(QByteArrayView line)
{
    const qsizetype i = skipBlanks(line, 0);
    const qsizetype end = trimEnd(line);
    if (i >= end || (line[i] != '=' && line[i] != '-'))
        return 0;
    for (qsizetype n = i; n < end; ++n) {
        if (line[n] != line[i])
            return 0;
    }
    return line[i] == '=' ? 1 : 2;
}

// A list item or quote line: "- ", "* ", "+ ", "1. ", "1) ", "> ", with "[ ] " for tasks.
struct Item
{
    qsizetype indent = 0;        // bytes before the marker
    qsizetype markerEnd = 0;     // after the marker
    qsizetype contentStart = 0;  // after the marker, its spaces and a task box
    bool quote = false;
    bool ordered = false;
    qint64 number = 0;
    char delimiter = 0;          // '.' or ')' of ordered items, the bullet otherwise
    qsizetype taskBox = -1;      // offset of "[ ]" or -1
};

std::optional<Item> itemAt(QByteArrayView line)
{
    Item item;
    qsizetype i = skipBlanks(line, 0);
    item.indent = i;
    if (i >= line.size())
        return std::nullopt;
    const char c = line[i];
    if (c == '>') {
        item.quote = true;
        item.delimiter = '>';
        item.markerEnd = i + 1;
    } else if ((c == '-' || c == '*' || c == '+') && (i + 1 >= line.size() || isBlank(line[i + 1]))) {
        if (isRule(line, i))
            return std::nullopt;
        item.delimiter = c;
        item.markerEnd = i + 1;
    } else if (isDigit(c)) {
        qsizetype n = i;
        while (n < line.size() && isDigit(line[n]) && n - i < 9)
            ++n;
        if (n >= line.size() || (line[n] != '.' && line[n] != ')') || (n + 1 < line.size() && !isBlank(line[n + 1])))
            return std::nullopt;
        item.ordered = true;
        item.number = line.sliced(i, n - i).toByteArray().toLongLong();
        item.delimiter = line[n];
        item.markerEnd = n + 1;
    } else {
        return std::nullopt;
    }
    item.contentStart = skipBlanks(line, item.markerEnd);
    if (!item.quote && item.contentStart + 3 <= line.size() && line[item.contentStart] == '['
        && (line[item.contentStart + 1] == ' ' || line[item.contentStart + 1] == 'x' || line[item.contentStart + 1] == 'X')
        && line[item.contentStart + 2] == ']' && (item.contentStart + 3 == line.size() || isBlank(line[item.contentStart + 3]))) {
        item.taskBox = item.contentStart;
        item.contentStart = skipBlanks(line, item.contentStart + 3);
    }
    return item;
}

// [text](target "title") starting at `open` ('['): its parts, or nullopt.
struct LinkParts
{
    qsizetype textStart, textEnd, targetStart, targetEnd, end;
};

std::optional<LinkParts> linkAt(QByteArrayView line, qsizetype open, qsizetype to)
{
    int depth = 0;
    qsizetype close = -1;
    for (qsizetype i = open; i < to; ++i) {
        if (line[i] == '\\') {
            ++i;
            continue;
        }
        if (line[i] == '[')
            ++depth;
        else if (line[i] == ']' && --depth == 0) {
            close = i;
            break;
        }
    }
    if (close < 0 || close + 1 >= to || line[close + 1] != '(')
        return std::nullopt;
    int parens = 0;
    for (qsizetype i = close + 1; i < to; ++i) {
        if (line[i] == '(')
            ++parens;
        else if (line[i] == ')' && --parens == 0) {
            const qsizetype targetStart = skipBlanks(line, close + 2);
            qsizetype targetEnd = targetStart;
            while (targetEnd < i && !isBlank(line[targetEnd]))
                ++targetEnd; // a title in quotes may follow
            return LinkParts{open + 1, close, targetStart, targetEnd, i + 1};
        }
    }
    return std::nullopt;
}

// "{width=300}" right after an image: the end of it, or `from` if there is none.
qsizetype attributesEnd(QByteArrayView line, qsizetype from, qsizetype to)
{
    if (from >= to || line[from] != '{')
        return from;
    const qsizetype close = line.sliced(0, to).indexOf('}', from);
    return close > from ? close + 1 : from;
}

// The value of `name=value` / `name="value"` in attributes (HTML or {width=300}), or empty.
QByteArray attribute(QByteArrayView attributes, QByteArrayView name)
{
    for (qsizetype at = attributes.indexOf(name); at >= 0; at = attributes.indexOf(name, at + 1)) {
        if (at > 0 && isWordChar(attributes[at - 1]))
            continue;
        qsizetype i = skipBlanks(attributes, at + name.size());
        if (i >= attributes.size() || attributes[i] != '=')
            continue;
        i = skipBlanks(attributes, i + 1);
        if (i < attributes.size() && (attributes[i] == '"' || attributes[i] == '\'')) {
            const qsizetype close = attributes.indexOf(attributes[i], i + 1);
            if (close > i)
                return attributes.sliced(i + 1, close - i - 1).toByteArray();
            continue;
        }
        qsizetype end = i;
        while (end < attributes.size() && !isBlank(attributes[end]) && attributes[end] != '}' && attributes[end] != '>'
               && attributes[end] != '/')
            ++end;
        return attributes.sliced(i, end - i).toByteArray();
    }
    return {};
}

int pixels(const QByteArray &value)
{
    QByteArray digits = value.trimmed();
    if (digits.endsWith("px"))
        digits.chop(2);
    bool ok = false;
    const int number = digits.toInt(&ok);
    return ok && number > 0 ? std::min(number, 10000) : 0;
}

// <img src="..." width="..."> at `i`: its end, or -1.
qsizetype imageTagEnd(QByteArrayView line, qsizetype i, qsizetype to)
{
    if (i + 4 >= to || line.sliced(i, 4).toByteArray().toLower() != "<img" || !isBlank(line[i + 4]))
        return -1;
    const qsizetype close = line.sliced(0, to).indexOf('>', i);
    return close > i ? close + 1 : -1;
}

// http://..., https://..., www....: the end of the URL starting at `i`, or -1.
qsizetype urlEnd(QByteArrayView line, qsizetype i, qsizetype to)
{
    const QByteArrayView rest = line.sliced(i, to - i);
    if (!rest.startsWith("http://") && !rest.startsWith("https://") && !rest.startsWith("www."))
        return -1;
    if (i > 0 && isWordChar(line[i - 1]))
        return -1;
    qsizetype end = i;
    while (end < to && !isBlank(line[end]) && line[end] != '<' && line[end] != '>' && line[end] != '"')
        ++end;
    while (end > i && QByteArrayView(".,;:!?)").contains(line[end - 1]))
        --end; // trailing punctuation is not part of it
    return end;
}

// A formatted piece of a line with its delimiters: **bold**, `code`, [text](url), ...
constexpr quint8 kSpanLink = 0x80; // with the TokenStyle flags
struct Span
{
    qsizetype open = 0;       // the opening delimiter
    qsizetype openLength = 0;
    qsizetype close = 0;      // the closing delimiter (for links: "](url)")
    qsizetype closeLength = 0;
    quint8 flags = 0;         // StyleBold, StyleItalic, StyleStrikethrough, StyleCode or kSpanLink
    qsizetype end() const { return close + closeLength; }
};

// Inline formatting between from and to, with a base kind and style. `spans` (optional)
// receives the formatted pieces, for the formatting commands.
// A footnote reference "[^id]" at `i`: returns its end, or -1.
qsizetype footnoteEnd(QByteArrayView line, qsizetype i, qsizetype to)
{
    if (i + 3 >= to || line[i] != '[' || line[i + 1] != '^')
        return -1;
    for (qsizetype j = i + 2; j < to; ++j) {
        const char c = line[j];
        if (c == ']')
            return j > i + 2 ? j + 1 : -1;
        if (isBlank(c) || c == '[' || c == '^')
            return -1;
    }
    return -1;
}

// A footnote definition "[^id]: text" at the start of a line: the id, or empty.
QByteArrayView footnoteDefinition(QByteArrayView line)
{
    const qsizetype i = skipBlanks(line, 0);
    const qsizetype end = i <= 3 ? footnoteEnd(line, i, line.size()) : -1;
    return end > 0 && end < line.size() && line[end] == ':' ? line.sliced(i + 2, end - 1 - (i + 2)) : QByteArrayView();
}

} // namespace

// Emoji shortcodes such as :smile: (all of GitHub's). Also used by the
// HTML export (MarkdownHtml.h).
QString markdownEmoji(QByteArrayView name)
{
    // GitHub's whole list (gemoji), generated into MarkdownEmoji.h, sorted for a binary search.
    const auto end = std::end(markdown::kEmoji);
    const auto it = std::lower_bound(std::begin(markdown::kEmoji), end, name, [](const markdown::EmojiEntry &entry, QByteArrayView key) {
        return QByteArrayView(entry.name) < key;
    });
    if (it == end || QByteArrayView(it->name) != name)
        return {};
    return QString::fromUtf8(it->utf8);
}

namespace {

QString emojiFor(QByteArrayView name)
{
    return markdownEmoji(name);
}

// The end of an emoji shortcode at `i` (the first ':'), or -1.
qsizetype emojiEnd(QByteArrayView line, qsizetype i, qsizetype to, QString *emoji)
{
    if (line[i] != ':' || (i > 0 && std::isalnum(quint8(line[i - 1]))))
        return -1;
    for (qsizetype j = i + 1; j < to && j - i <= 48; ++j) { // the longest name has 40 characters
        const char c = line[j];
        if (c == ':') {
            if (j == i + 1)
                return -1;
            *emoji = emojiFor(line.sliced(i + 1, j - i - 1));
            return emoji->isEmpty() ? -1 : j + 1;
        }
        if (!std::isalnum(quint8(c)) && c != '_' && c != '+' && c != '-')
            return -1;
    }
    return -1;
}

void inlineTokens(QByteArrayView line, qsizetype from, qsizetype to, TokenKind kind, quint8 style,
                  std::vector<Token> &out, int depth = 0, std::vector<Span> *spans = nullptr)
{
    const auto addSpan = [&](qsizetype open, qsizetype openLength, qsizetype close, qsizetype closeLength, quint8 flags) {
        if (spans)
            spans->push_back({open, openLength, close, closeLength, flags});
    };
    qsizetype plainStart = from;
    const auto flushPlain = [&](qsizetype until) {
        if (until > plainStart && (kind != TokenKind::Plain || style != 0))
            out.push_back({plainStart, until - plainStart, kind, style});
    };
    const auto markup = [&](qsizetype start, qsizetype length) {
        if (length > 0)
            out.push_back({start, length, TokenKind::Markup, StyleConceal});
    };
    for (qsizetype i = from; i < to;) {
        const char c = line[i];
        if (c == '\\' && i + 1 < to && std::ispunct(quint8(line[i + 1]))) {
            flushPlain(i);
            markup(i, 1);
            plainStart = i + 1;
            i += 2;
            continue;
        }
        if (c == '`') {
            qsizetype run = i;
            while (run < to && line[run] == '`')
                ++run;
            const QByteArrayView ticks = line.sliced(i, run - i);
            const qsizetype close = line.sliced(0, to).indexOf(ticks, run);
            if (close > run) {
                flushPlain(i);
                markup(i, run - i);
                out.push_back({run, close - run, TokenKind::Code, StyleCode});
                markup(close, run - i);
                addSpan(i, run - i, close, run - i, StyleCode);
                i = plainStart = close + (run - i);
                continue;
            }
            i = run;
            continue;
        }
        if ((c == '*' || c == '_') && depth < 4) {
            qsizetype run = i;
            while (run < to && line[run] == c && run - i < 3)
                ++run;
            const qsizetype count = run - i;
            const bool opens = run < to && !isBlank(line[run]) && !(c == '_' && i > 0 && isWordChar(line[i - 1]));
            bool found = false;
            if (opens) {
                // The closing run: same length, not after a blank.
                const QByteArray delimiter(int(count), c);
                for (qsizetype close = line.sliced(0, to).indexOf(delimiter, run); close > run;
                     close = line.sliced(0, to).indexOf(delimiter, close + 1)) {
                    if (isBlank(line[close - 1]) || (close + count < to && line[close + count] == c))
                        continue;
                    if (c == '_' && close + count < to && isWordChar(line[close + count]))
                        continue;
                    flushPlain(i);
                    markup(i, count);
                    const quint8 inner = style | (count >= 2 ? StyleBold : 0) | (count != 2 ? StyleItalic : 0);
                    inlineTokens(line, run, close, kind, inner, out, depth + 1, spans);
                    markup(close, count);
                    addSpan(i, count, close, count, quint8((count >= 2 ? StyleBold : 0) | (count != 2 ? StyleItalic : 0)));
                    i = plainStart = close + count;
                    found = true;
                    break;
                }
            }
            if (!found)
                i = run;
            continue;
        }
        if (c == '~' && i + 1 < to && line[i + 1] == '~') {
            const qsizetype close = line.sliced(0, to).indexOf("~~", i + 2);
            if (close > i + 2) {
                flushPlain(i);
                markup(i, 2);
                inlineTokens(line, i + 2, close, kind, style | StyleStrikethrough, out, depth + 1, spans);
                markup(close, 2);
                addSpan(i, 2, close, 2, StyleStrikethrough);
                i = plainStart = close + 2;
                continue;
            }
        }
        if (const qsizetype note = footnoteEnd(line, i, to); note > 0) { // [^1]: shown as [1], a link
            flushPlain(i);
            out.push_back({i, 1, TokenKind::Link, style});
            markup(i + 1, 1);
            out.push_back({i + 2, note - i - 2, TokenKind::Link, style});
            i = plainStart = note;
            continue;
        }
        if ((c == '[' || (c == '!' && i + 1 < to && line[i + 1] == '[')) && depth < 4) {
            const qsizetype open = c == '!' ? i + 1 : i;
            if (const auto link = linkAt(line, open, to)) {
                flushPlain(i);
                markup(i, link->textStart - i);
                inlineTokens(line, link->textStart, link->textEnd, TokenKind::Link,
                             style | (c == '!' ? StyleItalic : StyleUnderline), out, depth + 1, spans);
                const qsizetype stop = c == '!' ? attributesEnd(line, link->end, to) : link->end;
                markup(link->textEnd, stop - link->textEnd);
                if (c != '!')
                    addSpan(i, link->textStart - i, link->textEnd, stop - link->textEnd, kSpanLink);
                i = plainStart = stop;
                continue;
            }
        }
        if (c == '<') { // simple HTML: <kbd>keys</kbd>, <br>, <!-- comments -->
            const QByteArrayView rest = line.sliced(i, to - i);
            const auto startsWith = [&rest](const char *text) {
                return rest.size() >= qsizetype(strlen(text))
                       && rest.first(qsizetype(strlen(text))).compare(text, Qt::CaseInsensitive) == 0;
            };
            if (startsWith("<kbd>")) {
                const qsizetype close = QByteArray(rest.toByteArray()).toLower().indexOf("</kbd>", 5);
                if (close > 5) {
                    flushPlain(i);
                    markup(i, 5);
                    out.push_back({i + 5, close - 5, TokenKind::Code, quint8(style | StyleCode)});
                    markup(i + close, 6);
                    i = plainStart = i + close + 6;
                    continue;
                }
            }
            bool lineBreak = false;
            for (const char *tag : {"<br>", "<br/>", "<br />"}) {
                if (!lineBreak && startsWith(tag)) {
                    flushPlain(i);
                    markup(i, qsizetype(strlen(tag)));
                    i = plainStart = i + qsizetype(strlen(tag));
                    lineBreak = true;
                }
            }
            if (lineBreak)
                continue;
            // <details> (also with "open") and </details> are markup; <summary>...</summary> is the
            // title of the block, in bold.
            if (const qsizetype tagEnd = detailsTagEnd(line.sliced(0, to), i); tagEnd > i) {
                flushPlain(i);
                markup(i, tagEnd - i);
                i = plainStart = tagEnd;
                continue;
            }
            if (startsWith("</details>")) {
                flushPlain(i);
                markup(i, 10);
                i = plainStart = i + 10;
                continue;
            }
            if (startsWith("<summary>")) {
                const qsizetype close = QByteArray(rest.toByteArray()).toLower().indexOf("</summary>", 9);
                const qsizetype titleEnd = close > 0 ? i + close : to;
                flushPlain(i);
                markup(i, 9);
                inlineTokens(line, i + 9, titleEnd, TokenKind::Heading, quint8(style | StyleBold), out, depth + 1, spans);
                if (close > 0)
                    markup(titleEnd, 10);
                i = plainStart = close > 0 ? titleEnd + 10 : to;
                continue;
            }
            if (startsWith("<!--")) {
                const qsizetype close = rest.indexOf("-->", 4);
                if (close > 0) {
                    flushPlain(i);
                    out.push_back({i, close + 3, TokenKind::Comment, StyleConceal});
                    i = plainStart = i + close + 3;
                    continue;
                }
            }
        }
        if (const qsizetype tagEnd = c == '<' ? imageTagEnd(line, i, to) : -1; tagEnd > i) {
            flushPlain(i);
            out.push_back({i, tagEnd - i, TokenKind::Tag, 0});
            i = plainStart = tagEnd;
            continue;
        }
        if (c == '<') {
            const qsizetype close = line.sliced(0, to).indexOf('>', i + 1);
            const QByteArrayView inside = close > i ? line.sliced(i + 1, close - i - 1) : QByteArrayView();
            if (!inside.isEmpty() && !inside.contains(' ') && (inside.contains(':') || inside.contains('@'))) {
                flushPlain(i);
                markup(i, 1);
                out.push_back({i + 1, close - i - 1, TokenKind::Link, quint8(style | StyleUnderline)});
                markup(close, 1);
                i = plainStart = close + 1;
                continue;
            }
        }
        if (const qsizetype end = urlEnd(line, i, to); end > i) {
            flushPlain(i);
            out.push_back({i, end - i, TokenKind::Link, quint8(style | StyleUnderline)});
            i = plainStart = end;
            continue;
        }
        ++i;
    }
    flushPlain(to);
}

class MarkdownHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype end = trimEnd(line);
        qsizetype i = skipBlanks(line, 0);
        if (i >= end)
            return;
        if (const qsizetype fence = fenceAt(line, i)) {
            tokens.push_back({i, fence, TokenKind::Markup, 0});
            const qsizetype info = skipBlanks(line, i + fence);
            if (info < end)
                tokens.push_back({info, end - info, TokenKind::Tag, 0});
            return;
        }
        if (const auto [level, text] = headingAt(line, i); level > 0) {
            const size_t first = tokens.size();
            tokens.push_back({i, text - i, TokenKind::Markup, StyleConceal});
            inlineTokens(line, text, end, TokenKind::Heading, StyleBold, tokens);
            for (size_t t = first; t < tokens.size(); ++t)
                tokens[t].heading = quint8(level);
            return;
        }
        if (isRule(line, i) || setextLevel(line) == 1) {
            tokens.push_back({i, end - i, TokenKind::Markup, 0});
            return;
        }
        TokenKind kind = TokenKind::Plain;
        quint8 style = 0;
        // Quotes (also nested) and one list marker.
        while (i < end && line[i] == '>') {
            tokens.push_back({i, 1, TokenKind::Markup, 0});
            i = skipBlanks(line, i + 1);
            kind = TokenKind::Quote;
            style = StyleItalic;
        }
        if (kind == TokenKind::Quote && alertAt(line, i) >= 0) { // [!NOTE]: the word in bold
            tokens.push_back({i, 2, TokenKind::Markup, StyleConceal});
            tokens.push_back({i + 2, end - 1 - (i + 2), TokenKind::Heading, StyleBold});
            tokens.push_back({end - 1, 1, TokenKind::Markup, StyleConceal});
            return;
        }
        if (const auto item = itemAt(line.sliced(0, end)); item && !item->quote && item->indent >= i - (i > 0 ? 0 : 0)
                                                          && item->markerEnd > i) {
            if (item->taskBox >= 0) { // the checkbox replaces the bullet in the rendered view
                tokens.push_back({item->indent, item->taskBox - item->indent, TokenKind::Punctuation,
                                  quint8(item->ordered ? 0 : StyleConceal)});
                tokens.push_back({item->taskBox, 3, TokenKind::Boolean, 0});
            } else {
                tokens.push_back({item->indent, item->markerEnd - item->indent, TokenKind::Punctuation, 0});
            }
            i = item->contentStart;
        }
        // A table row: | a | b |
        if (line[skipBlanks(line, 0)] == '|') {
            const QByteArrayView row = line.sliced(i, end - i);
            const bool separator = std::all_of(row.begin(), row.end(), [](char c) {
                return c == '|' || c == '-' || c == ':' || isBlank(c);
            });
            if (separator) {
                tokens.push_back({i, end - i, TokenKind::Markup, 0});
                return;
            }
            qsizetype cell = i;
            for (qsizetype n = i; n <= end; ++n) {
                if (n == end || line[n] == '|') {
                    inlineTokens(line, cell, n, kind, style, tokens);
                    if (n < end)
                        tokens.push_back({n, 1, TokenKind::Punctuation, 0});
                    cell = n + 1;
                }
            }
            return;
        }
        inlineTokens(line, i, end, kind, style, tokens);
    }
};

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::MarkdownFormat", text);
}

// ---------------------------------------------------------------- formatting commands

std::vector<Span> spansOf(QByteArrayView line)
{
    std::vector<Token> tokens;
    std::vector<Span> spans;
    const qsizetype start = skipBlanks(line, 0);
    if (start < line.size() && fenceAt(line, start))
        return spans;
    inlineTokens(line, 0, trimEnd(line), TokenKind::Plain, 0, tokens, 0, &spans);
    return spans;
}

// The innermost span with `flag` that holds [s, e) (or the caret s == e), or nullptr.
const Span *spanAround(const std::vector<Span> &spans, quint8 flag, qsizetype s, qsizetype e)
{
    const Span *found = nullptr;
    for (const Span &span : spans) {
        if (!(span.flags & flag))
            continue;
        const bool holds = s == e ? s >= span.open + span.openLength && s <= span.close
                                  : s >= span.open && e <= span.end() && s < span.close && e > span.open + span.openLength;
        if (holds && (!found || span.end() - span.open < found->end() - found->open))
            found = &span;
    }
    return found;
}

struct LineText
{
    QByteArray text;
    qsizetype start = 0; // in the request
    qsizetype end = 0;   // without '\r' and '\n'
};

std::vector<LineText> splitLines(QByteArrayView text)
{
    std::vector<LineText> lines;
    for (qsizetype start = 0;;) {
        qsizetype end = text.indexOf('\n', start);
        const bool last = end < 0;
        if (last)
            end = text.size();
        qsizetype contentEnd = end;
        if (contentEnd > start && text[contentEnd - 1] == '\r')
            --contentEnd;
        lines.push_back({text.sliced(start, contentEnd - start).toByteArray(), start, contentEnd});
        if (last)
            break;
        start = end + 1;
    }
    return lines;
}

// The selected part of a line: [s, e) inside it (the caret: s == e), or nullopt if the
// selection does not touch it.
std::optional<std::pair<qsizetype, qsizetype>> selectedPart(const LineText &line, const FormatRequest &request)
{
    const qsizetype s = std::max(request.selectionStart, line.start);
    const qsizetype e = std::min(request.selectionEnd, line.end);
    if (s > e || (request.selectionStart != request.selectionEnd && s == e && line.start != line.end))
        return std::nullopt;
    return std::make_pair(s - line.start, e - line.start);
}

bool isBlankLine(QByteArrayView line)
{
    return skipBlanks(line, 0) >= trimEnd(line);
}

struct InlineCommand
{
    const char *id;
    quint8 flag;
    const char *delimiter;
};
constexpr InlineCommand kInlineCommands[] = {
    {"bold", StyleBold, "**"},
    {"italic", StyleItalic, "*"},
    {"strikethrough", StyleStrikethrough, "~~"},
    {"code", StyleCode, "`"},
    {"link", kSpanLink, ""},
};

const InlineCommand *inlineCommand(const QString &id)
{
    for (const InlineCommand &command : kInlineCommands) {
        if (id == QLatin1String(command.id))
            return &command;
    }
    return nullptr;
}

// What a line is as a block: its heading level, list kind, quote.
struct BlockInfo
{
    enum class List { None, Bullet, Ordered, Task };
    int heading = 0;          // 1-6
    List list = List::None;
    bool quote = false;
    qsizetype markStart = 0;  // the heading or list marker (after the indentation)
    qsizetype markEnd = 0;    // where the text starts
};

BlockInfo blockInfo(QByteArrayView line)
{
    BlockInfo info;
    const qsizetype i = skipBlanks(line, 0);
    info.markStart = info.markEnd = i;
    if (i < line.size() && line[i] == '>') {
        info.quote = true;
        info.markEnd = i + 1 < line.size() && line[i + 1] == ' ' ? i + 2 : i + 1;
        return info;
    }
    if (const auto [level, text] = headingAt(line, i); level > 0) {
        info.heading = level;
        info.markEnd = text;
        return info;
    }
    if (const auto item = itemAt(line); item && !item->quote) {
        info.list = item->taskBox >= 0 ? BlockInfo::List::Task
                    : item->ordered    ? BlockInfo::List::Ordered
                                       : BlockInfo::List::Bullet;
        info.markEnd = item->contentStart;
    }
    return info;
}

// A changed line and where its old positions (columns) went.
struct LineChange
{
    QByteArray text;
    std::function<qsizetype(qsizetype)> map;
};

LineChange unchanged(const LineText &line)
{
    return {line.text, [](qsizetype column) { return column; }};
}

// [from, to) of the line becomes `with`: positions inside it go to its end.
LineChange replaced(const LineText &line, qsizetype from, qsizetype to, const QByteArray &with)
{
    const qsizetype delta = with.size() - (to - from);
    return {line.text.left(from) + with + line.text.mid(to), [=](qsizetype column) {
                if (column < from || (column == from && from == to && from > 0 && to < line.text.size()))
                    return column;
                if (column < to || (column == to && from == to))
                    return from + with.size();
                return column + delta;
            }};
}

// Rebuilds the request's text line by line.
FormatEdit editLines(const FormatRequest &request, const std::function<LineChange(const LineText &, int index)> &change)
{
    const std::vector<LineText> lines = splitLines(request.text);
    FormatEdit edit;
    edit.selectionStart = edit.selectionEnd = -1;
    for (size_t index = 0; index < lines.size(); ++index) {
        const LineText &line = lines[index];
        const LineChange changed = change(line, int(index));
        const qsizetype base = edit.replacement.size();
        if (request.selectionStart >= line.start && request.selectionStart <= line.end && edit.selectionStart < 0)
            edit.selectionStart = base + changed.map(request.selectionStart - line.start);
        if (request.selectionEnd >= line.start && request.selectionEnd <= line.end)
            edit.selectionEnd = base + changed.map(request.selectionEnd - line.start);
        edit.replacement += changed.text;
        const qsizetype next = index + 1 < lines.size() ? lines[index + 1].start : request.text.size();
        edit.replacement += request.text.sliced(line.end, next - line.end).toByteArray(); // its line ending
    }
    edit.selectionStart = std::max<qsizetype>(0, edit.selectionStart);
    edit.selectionEnd = edit.selectionEnd < 0 ? edit.replacement.size() : edit.selectionEnd;
    edit.selectionEnd = std::max(edit.selectionStart, edit.selectionEnd);
    return edit;
}

// Removes the delimiters of `span` (keeping `keep` as the new delimiters, e.g. "*" when
// bold goes from ***text***).
LineChange unwrap(const LineText &line, const Span &span, const QByteArray &keep, const QByteArray &inner)
{
    const qsizetype open = span.open;
    const qsizetype innerStart = open + keep.size();
    const qsizetype removedOpen = span.openLength - keep.size();
    const qsizetype removedClose = span.closeLength - keep.size();
    const qsizetype close = span.close;
    const qsizetype end = span.end();
    return {line.text.left(open) + keep + inner + keep + line.text.mid(end), [=](qsizetype column) {
                if (column <= open)
                    return column;
                if (column <= open + span.openLength)
                    return innerStart;
                if (column <= close)
                    return column - removedOpen;
                if (column < end)
                    return close - removedOpen;
                return column - removedOpen - removedClose;
            }};
}

LineChange applyInline(const InlineCommand &command, bool active, const LineText &line, const FormatRequest &request)
{
    const auto part = selectedPart(line, request);
    if (!part)
        return unchanged(line);
    const QByteArray &text = line.text;
    const bool caretOnly = request.selectionStart == request.selectionEnd;
    qsizetype s = part->first;
    qsizetype e = part->second;
    if (active) {
        const std::vector<Span> spans = spansOf(text);
        const Span *span = spanAround(spans, command.flag, s, e);
        if (!span)
            return unchanged(line);
        QByteArray keep;
        if (command.flag == StyleBold || command.flag == StyleItalic) {
            const quint8 rest = span->flags & ~command.flag & (StyleBold | StyleItalic);
            const char c = text[span->open];
            keep = rest == StyleBold ? QByteArray(2, c) : rest == StyleItalic ? QByteArray(1, c) : QByteArray();
        }
        const QByteArray inner = text.mid(span->open + span->openLength, span->close - span->open - span->openLength);
        return unwrap(line, *span, keep, inner);
    }
    if (!caretOnly && isBlankLine(QByteArrayView(text).sliced(s, e - s)))
        return unchanged(line);
    const qsizetype selectedStart = s;
    const qsizetype selectedEnd = e;
    if (caretOnly) { // the word at the caret
        while (s > 0 && isWordChar(text[s - 1]))
            --s;
        while (e < text.size() && isWordChar(text[e]))
            ++e;
    }
    while (s < e && isBlank(text[s])) // "** bold**" is no bold: blanks stay outside
        ++s;
    while (e > s && isBlank(text[e - 1]))
        --e;
    const QByteArray inner = text.mid(s, e - s);
    QByteArray open = command.delimiter;
    QByteArray close = command.delimiter;
    qsizetype newStart = 0;
    qsizetype newEnd = 0;
    if (command.flag == kSpanLink) {
        const bool url = inner.startsWith("http://") || inner.startsWith("https://") || inner.startsWith("www.");
        if (url || inner.isEmpty()) { // [|](url): the text is typed next
            open = "[](";
            close = ")";
            newStart = newEnd = s + 1;
        } else { // [text](|https://|): the target is selected
            open = "[";
            close = "](https://)";
            newStart = e + 3; // after "[" + text + "]("
            newEnd = newStart + 8;
        }
    } else {
        if (command.flag == StyleCode && inner.contains('`'))
            open = close = "``";
        newStart = s + open.size();
        newEnd = e + open.size();
    }
    const qsizetype openSize = open.size();
    const qsizetype closeSize = close.size();
    const bool link = command.flag == kSpanLink;
    return {text.left(s) + open + inner + close + text.mid(e), [=](qsizetype column) {
                if (!caretOnly && column == selectedStart)
                    return newStart;
                if (!caretOnly && column == selectedEnd)
                    return newEnd;
                if (caretOnly && (link || inner.isEmpty()))
                    return column == selectedStart ? newStart : column;
                if (column < s)
                    return column;
                if (column <= e)
                    return column + openSize;
                return column + openSize + closeSize;
            }};
}

} // namespace

std::vector<FormatCommand> MarkdownFormat::commands() const
{
    const auto text = [](const char *source) { return QCoreApplication::translate("wplus::MarkdownFormat", source); };
    const auto command = [&](const char *id, const char *label, const char *icon, const char *symbol,
                             const char *shortcut, bool separator = false) {
        FormatCommand result;
        result.id = QLatin1String(id);
        result.text = text(label);
        result.icon = QLatin1String(icon);
        result.symbol = QLatin1String(symbol);
        result.shortcut = QLatin1String(shortcut);
        result.separatorBefore = separator;
        return result;
    };
    return {
        command("bold", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Bold"), "format-text-bold", "B", "Ctrl+B"),
        command("italic", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Italic"), "format-text-italic", "I", "Ctrl+I"),
        command("strikethrough", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Strikethrough"), "format-text-strikethrough",
                "S", "Ctrl+Shift+X"),
        command("code", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Inline Code"), "", "code", "Ctrl+E"),
        command("link", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Link"), "", "link", "Ctrl+K"),
        command("heading1", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Heading 1"), "", "H1", "Ctrl+1", true),
        command("heading2", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Heading 2"), "", "H2", "Ctrl+2"),
        command("heading3", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Heading 3"), "", "H3", "Ctrl+3"),
        command("bulletList", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Bulleted List"), "", "list", "Ctrl+Shift+8", true),
        command("numberedList", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Numbered List"), "", "numbered", "Ctrl+Shift+7"),
        command("taskList", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Task List"), "", "task", "Ctrl+Shift+9"),
        command("quote", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Quote"), "", "quote", "Ctrl+Shift+Q"),
        // With drop-downs (1.23): the language of a code block, an alert box, an image from a file.
        [&] {
            FormatCommand block = command("codeBlock", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Code Block"), "",
                                          "codeblock", "", true);
            block.checkable = false;
            return block;
        }(),
        [&] {
            FormatCommand image = command("image", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Image"), "insert-image",
                                          "image", "");
            image.checkable = false;
            return image;
        }(),
        // A table: the selected lines as a table, or a new one; more in its drop-down.
        [&] {
            FormatCommand table = command("table", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Table"), "", "table", "");
            table.checkable = false;
            return table;
        }(),
    };
}

void *MarkdownFormat::extension(QByteArrayView name)
{
    if (name == QByteArrayView(kCommentSyntaxExtension))
        return &m_commentSyntax;
    if (name == QByteArrayView(kFormatCommandFormsExtension))
        return const_cast<std::vector<FormatCommandForm> *>(&forms());
    if (name == QByteArrayView(kHtmlExporterExtension)) { // File > Export as HTML, rendered (1.34)
        static MarkdownHtmlExporter exporter;
        return static_cast<HtmlExporter *>(&exporter);
    }
    if (name != QByteArrayView(kFormatCommandVariantsExtension))
        return nullptr;
    const auto text = [](const char *source) { return QCoreApplication::translate("wplus::MarkdownFormat", source); };
    m_variants.clear();
    // Code blocks in the languages w+ highlights most often (the word after ``` names it).
    const std::pair<const char *, QString> languages[] = {
        {"json", QStringLiteral("JSON")},         {"yaml", QStringLiteral("YAML")},
        {"xml", QStringLiteral("XML")},           {"html", QStringLiteral("HTML")},
        {"ini", QStringLiteral("INI")},           {"markdown", QStringLiteral("Markdown")},
        {"bash", QStringLiteral("Bash")},         {"powershell", QStringLiteral("PowerShell")},
        {"batch", QStringLiteral("Batch")},       {"python", QStringLiteral("Python")},
        {"javascript", QStringLiteral("JavaScript")}, {"typescript", QStringLiteral("TypeScript")},
        {"php", QStringLiteral("PHP")},           {"csharp", QStringLiteral("C#")},
        {"cpp", QStringLiteral("C++")},           {"java", QStringLiteral("Java")},
        {"sql", QStringLiteral("SQL")},           {"css", QStringLiteral("CSS")},
        {"text", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Plain Text"))},
    };
    bool first = true;
    for (const auto &[id, label] : languages) {
        m_variants.push_back({QStringLiteral("codeBlock"), QStringLiteral("code:") + QLatin1String(id), label, {},
                              std::exchange(first, false) ? false : QLatin1String(id) == QLatin1String("bash")
                                                                  || QLatin1String(id) == QLatin1String("text")});
    }
    const std::pair<const char *, const char *> alerts[] = {
        {"note", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Note")},
        {"tip", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Tip")},
        {"important", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Important")},
        {"warning", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Warning")},
        {"caution", QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Caution")},
    };
    for (const auto &[id, label] : alerts)
        m_variants.push_back({QStringLiteral("quote"), QStringLiteral("alert:") + QLatin1String(id), text(label), {}, false});
    m_variants.push_back({QStringLiteral("image"), QStringLiteral("image:file"),
                          text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "From File...")),
                          text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Images (*.png *.jpg *.jpeg *.gif *.svg *.webp *.bmp)")),
                          false});
    // Tables; the forms are asked for by the host (1.49).
    m_variants.push_back({QStringLiteral("table"), QStringLiteral("table:new"),
                          text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Insert Table...")), {}, false});
    m_variants.push_back({QStringLiteral("table"), QStringLiteral("table:convert"),
                          text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Convert Selection to Table")), {}, true});
    m_variants.push_back({QStringLiteral("table"), QStringLiteral("table:pattern"),
                          text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Convert Selection with a Pattern...")), {}, false});
    return &m_variants;
}

const std::vector<FormatCommandForm> &MarkdownFormat::forms()
{
    const auto text = [](const char *source) { return QCoreApplication::translate("wplus::MarkdownFormat", source); };
    using Kind = FormatCommandField::Kind;
    const auto field = [](const char *key, const QString &label, Kind kind, const QString &value) {
        FormatCommandField result;
        result.key = QLatin1String(key);
        result.label = label;
        result.kind = kind;
        result.value = value;
        return result;
    };
    const QStringList choices{QStringLiteral("auto"), QStringLiteral("yes"), QStringLiteral("no")};
    const QStringList choiceTexts{text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Automatic")),
                                  text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Yes")),
                                  text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "No"))};
    m_forms.clear();

    FormatCommandForm insert;
    insert.variant = QStringLiteral("table:new");
    insert.title = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Insert Table"));
    FormatCommandField rows = field("rows", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Rows:")), Kind::Number, QStringLiteral("3"));
    rows.minimum = 1;
    rows.maximum = 500;
    FormatCommandField columns = field("columns", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Columns:")), Kind::Number,
                                       QStringLiteral("3"));
    columns.minimum = 1;
    columns.maximum = 30;
    insert.fields = {rows, columns,
                     field("headerRow", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Header row")), Kind::Check, QStringLiteral("1")),
                     field("headerColumn", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Header column (first column in bold)")),
                           Kind::Check, QStringLiteral("0"))};
    insert.help = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat",
                                         "Markdown tables always have a header row; without one it stays empty."));
    m_forms.push_back(insert);

    FormatCommandForm pattern;
    pattern.variant = QStringLiteral("table:pattern");
    pattern.title = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Convert Selection with a Pattern"));
    FormatCommandField line = field("pattern", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Pattern:")), Kind::Text,
                                    QStringLiteral("{**Name}: {Value}"));
    pattern.fields.push_back(line);
    pattern.fields.push_back(field("regex", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Regular expression (groups are the columns)")),
                                   Kind::Check, QStringLiteral("0")));
    FormatCommandField header = field("header", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "First line is the header:")),
                                      Kind::Choice, QStringLiteral("auto"));
    header.choiceValues = choices;
    header.choiceTexts = choiceTexts;
    header.toolTip = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Automatic: the names in the pattern are the header"));
    pattern.fields.push_back(header);
    FormatCommandField first = field("bold", text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "First column in bold:")),
                                     Kind::Choice, QStringLiteral("auto"));
    first.choiceValues = choices;
    first.choiceTexts = choiceTexts;
    first.toolTip = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "Automatic: columns written as {**Name}"));
    pattern.fields.push_back(first);
    pattern.help = text(QT_TRANSLATE_NOOP("wplus::MarkdownFormat",
                                          "{Name} is a column with its header, {**Name} a column in bold, {} a column without a name, "
                                          "{-} text that is left out, * any text. Spaces match any white space; everything else "
                                          "is matched as written. Lines that do not match keep their text in the first column.\n"
                                          "Example: {**Table}: {Rows}, {Result}, {Time}"));
    pattern.preview = true;
    m_forms.push_back(pattern);
    return m_forms;
}

namespace {

// Lines of a request as they are ("\r" stays at the end of a line).
QList<QByteArray> requestLines(const FormatRequest &request)
{
    return request.text.toByteArray().split('\n');
}

// A fenced code block around the touched lines, or an empty one on a blank line (1.23).
FormatEdit codeBlock(const FormatRequest &request, const QString &language)
{
    const QByteArray text = request.text.toByteArray();
    const QByteArray ending = request.lineEnding.toByteArray();
    const QByteArray fence = "```" + language.toLatin1();
    FormatEdit edit;
    if (text.trimmed().isEmpty()) {
        edit.replacement = fence + ending + ending + "```";
        edit.selectionStart = edit.selectionEnd = fence.size() + ending.size();
        return edit;
    }
    edit.replacement = fence + ending + text + ending + "```";
    edit.selectionStart = fence.size() + ending.size() + request.selectionStart;
    edit.selectionEnd = fence.size() + ending.size() + request.selectionEnd;
    return edit;
}

// An alert box ("> [!NOTE]") around the touched lines.
std::optional<FormatEdit> alertBox(const FormatRequest &request, const QByteArray &kind)
{
    static const QList<QByteArray> kinds{"NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"};
    if (!kinds.contains(kind))
        return std::nullopt;
    const QByteArray ending = request.lineEnding.toByteArray();
    FormatEdit edit;
    edit.replacement = "> [!" + kind + "]";
    if (request.text.toByteArray().trimmed().isEmpty()) {
        edit.replacement += ending + "> ";
    } else {
        for (const QByteArray &line : requestLines(request)) {
            const QByteArray content = line.endsWith('\r') ? line.chopped(1) : line;
            edit.replacement += ending + (content.trimmed().isEmpty() ? QByteArray(">") : "> " + content);
        }
    }
    edit.selectionStart = edit.selectionEnd = edit.replacement.size();
    return edit;
}

// An image at the selection: ![selected text](path); without a file the path is selected to be typed over.
FormatEdit insertImage(const FormatRequest &request, const QString &path)
{
    const QByteArray text = request.text.toByteArray();
    const QByteArray selected = text.mid(request.selectionStart, request.selectionEnd - request.selectionStart);
    QByteArray alt = selected.contains('\n') ? QByteArray() : selected.trimmed();
    if (alt.isEmpty())
        alt = path.isEmpty() ? QCoreApplication::translate("wplus::MarkdownFormat", "Description").toUtf8()
                             : QFileInfo(path).completeBaseName().toUtf8();
    QByteArray target = path.isEmpty() ? QByteArray("image.png") : path.toUtf8();
    if (target.contains(' '))
        target = '<' + target + '>';
    const QByteArray markup = "![" + alt + "](" + target + ")";
    FormatEdit edit;
    edit.replacement = text.left(request.selectionStart) + markup + text.mid(request.selectionEnd);
    if (path.isEmpty()) {
        edit.selectionStart = request.selectionStart + 2 + alt.size() + 2;
        edit.selectionEnd = edit.selectionStart + target.size();
    } else {
        edit.selectionStart = edit.selectionEnd = request.selectionStart + markup.size();
    }
    return edit;
}

} // namespace

namespace {

// The values of a form ("key=value" lines after the command's id, 1.49).
QHash<QString, QString> formValues(const QString &id)
{
    QHash<QString, QString> values;
    const QStringList lines = id.split(QLatin1Char('\n'));
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype equals = lines[i].indexOf(QLatin1Char('='));
        if (equals > 0)
            values.insert(lines[i].left(equals), lines[i].mid(equals + 1));
    }
    return values;
}

// A new table on the caret's line when it is blank, else after the touched lines.
FormatEdit insertTable(const FormatRequest &request, const markdown::NewTable &spec)
{
    const QByteArray text = request.text.toByteArray();
    const QByteArray ending = request.lineEnding.toByteArray();
    qsizetype cellStart = 0;
    qsizetype cellEnd = 0;
    const QByteArray table = markdown::newTable(spec, ending, &cellStart, &cellEnd);
    FormatEdit edit;
    if (text.trimmed().isEmpty()) {
        edit.replacement = table;
    } else {
        edit.replacement = text + ending + ending + table;
        cellStart += text.size() + 2 * ending.size();
        cellEnd += text.size() + 2 * ending.size();
    }
    edit.selectionStart = cellStart;
    edit.selectionEnd = cellEnd;
    return edit;
}

} // namespace

std::optional<FormatEdit> MarkdownFormat::tableCommand(const QString &id, const FormatRequest &request) const
{
    const QString command = id.section(QLatin1Char('\n'), 0, 0);
    const QHash<QString, QString> values = formValues(id);
    const bool selected = request.selectionStart != request.selectionEnd
                          && !QByteArrayView(request.text)
                                  .sliced(request.selectionStart, request.selectionEnd - request.selectionStart)
                                  .trimmed()
                                  .isEmpty();
    if (command == QLatin1String("table:new") || (command == QLatin1String("table") && !selected)) {
        markdown::NewTable spec;
        spec.rows = values.value(QStringLiteral("rows"), QStringLiteral("3")).toInt();
        spec.columns = values.value(QStringLiteral("columns"), QStringLiteral("3")).toInt();
        spec.headerRow = values.value(QStringLiteral("headerRow"), QStringLiteral("1")) == QLatin1String("1");
        spec.headerColumn = values.value(QStringLiteral("headerColumn")) == QLatin1String("1");
        return insertTable(request, spec);
    }
    markdown::TableOptions options;
    if (command == QLatin1String("table:pattern")) {
        options.pattern = values.value(QStringLiteral("pattern"));
        options.regex = values.value(QStringLiteral("regex")) == QLatin1String("1");
        options.header = markdown::choiceFrom(values.value(QStringLiteral("header")));
        options.boldFirst = markdown::choiceFrom(values.value(QStringLiteral("bold")));
    } else if (command != QLatin1String("table") && command != QLatin1String("table:convert")) {
        return std::nullopt;
    }
    const std::optional<QByteArray> table = markdown::linesToTable(request.text, options, request.lineEnding);
    if (!table)
        return std::nullopt;
    FormatEdit edit;
    edit.replacement = *table;
    edit.selectionStart = edit.selectionEnd = table->size();
    return edit;
}

QStringList MarkdownFormat::activeCommands(const FormatRequest &request) const
{
    QStringList active;
    const std::vector<LineText> lines = splitLines(request.text);
    // Inline formatting: every touched line with selected text has it around the selection.
    std::vector<std::vector<Span>> spans(lines.size());
    for (size_t index = 0; index < lines.size(); ++index) {
        if (selectedPart(lines[index], request))
            spans[index] = spansOf(lines[index].text);
    }
    for (const InlineCommand &command : kInlineCommands) {
        bool all = true;
        bool any = false;
        for (size_t index = 0; index < lines.size() && all; ++index) {
            const auto part = selectedPart(lines[index], request);
            if (!part)
                continue;
            if (part->first != part->second
                && isBlankLine(QByteArrayView(lines[index].text).sliced(part->first, part->second - part->first)))
                continue;
            any = true;
            all = spanAround(spans[index], command.flag, part->first, part->second) != nullptr;
        }
        if (any && all)
            active << QLatin1String(command.id);
    }
    // Blocks: every non-blank line is one.
    int heading = -1;
    int lists[4] = {0, 0, 0, 0};
    int quotes = 0;
    int counted = 0;
    for (const LineText &line : lines) {
        if (isBlankLine(line.text))
            continue;
        const BlockInfo info = blockInfo(line.text);
        ++counted;
        heading = heading == -1 || heading == info.heading ? info.heading : 0;
        ++lists[int(info.list)];
        quotes += info.quote ? 1 : 0;
    }
    if (counted > 0) {
        if (heading > 0 && heading <= 3)
            active << QStringLiteral("heading%1").arg(heading);
        if (lists[int(BlockInfo::List::Bullet)] == counted)
            active << QStringLiteral("bulletList");
        if (lists[int(BlockInfo::List::Ordered)] == counted)
            active << QStringLiteral("numberedList");
        if (lists[int(BlockInfo::List::Task)] == counted)
            active << QStringLiteral("taskList");
        if (quotes == counted)
            active << QStringLiteral("quote");
    }
    return active;
}

std::optional<FormatEdit> MarkdownFormat::applyCommand(const QString &id, const FormatRequest &request) const
{
    // The commands with drop-downs (1.23).
    if (id == QLatin1String("codeBlock"))
        return codeBlock(request, {});
    if (id.startsWith(QLatin1String("code:")))
        return codeBlock(request, id.mid(5));
    if (id.startsWith(QLatin1String("alert:")))
        return alertBox(request, id.mid(6).toUpper().toLatin1());
    if (id == QLatin1String("image"))
        return insertImage(request, {});
    if (id.startsWith(QLatin1String("image:file\n")))
        return insertImage(request, id.section(QLatin1Char('\n'), 1));
    if (id == QLatin1String("table") || id.startsWith(QLatin1String("table:")))
        return tableCommand(id, request);

    const bool active = activeCommands(request).contains(id);
    if (const InlineCommand *command = inlineCommand(id)) {
        return editLines(request, [&](const LineText &line, int) { return applyInline(*command, active, line, request); });
    }

    const bool single = !request.text.contains('\n');
    if (id.startsWith(QLatin1String("heading"))) {
        const int level = id.mid(7).toInt();
        if (level < 1 || level > 6)
            return std::nullopt;
        return editLines(request, [&](const LineText &line, int) {
            if (isBlankLine(line.text) && !single)
                return unchanged(line);
            const BlockInfo info = blockInfo(line.text);
            const QByteArray mark = active ? QByteArray() : QByteArray(level, '#') + ' ';
            if (info.heading > 0 || active)
                return replaced(line, info.markStart, info.markEnd, mark);
            return replaced(line, info.markStart, info.markStart, mark); // before the text (and a list marker)
        });
    }
    if (id == QLatin1String("bulletList") || id == QLatin1String("numberedList") || id == QLatin1String("taskList")) {
        int number = 0;
        return editLines(request, [&](const LineText &line, int) {
            if (isBlankLine(line.text) && !single)
                return unchanged(line);
            const BlockInfo info = blockInfo(line.text);
            QByteArray mark;
            if (!active) {
                if (id == QLatin1String("numberedList"))
                    mark = QByteArray::number(++number) + ". ";
                else
                    mark = id == QLatin1String("taskList") ? "- [ ] " : "- ";
            }
            qsizetype from = info.markStart;
            qsizetype to = info.list != BlockInfo::List::None ? info.markEnd : info.markStart;
            if (info.heading > 0) // a heading stays one: the marker goes in front of it
                to = from;
            if (info.quote) // inside a quote: after "> "
                from = to = info.markEnd;
            return replaced(line, from, to, mark);
        });
    }
    if (id == QLatin1String("quote")) {
        return editLines(request, [&](const LineText &line, int) {
            const BlockInfo info = blockInfo(line.text);
            if (active)
                return info.quote ? replaced(line, info.markStart, info.markEnd, {}) : unchanged(line);
            return replaced(line, 0, 0, isBlankLine(line.text) ? QByteArray(">") : QByteArray("> "));
        });
    }
    return std::nullopt;
}

int MarkdownFormat::detect(const QString &fileName, QByteArrayView head) const
{
    Q_UNUSED(head);
    static const QStringList suffixes{QStringLiteral("md"), QStringLiteral("markdown"), QStringLiteral("mdown"),
                                      QStringLiteral("mkd"), QStringLiteral("mkdn"), QStringLiteral("mdwn"),
                                      QStringLiteral("mdx")};
    return suffixes.contains(QFileInfo(fileName).suffix().toLower()) ? 100 : 0;
}

SyntaxHighlighter *MarkdownFormat::createHighlighter() const
{
    return new MarkdownHighlighter;
}

namespace {

// Emphasis and code spans whose markup opens on one line of a paragraph and closes on a later
// one: the line-by-line highlighting cannot see them, so they become ranges of the tree (the
// markup concealed, the text between styled). Pairs on one line are the highlighter's.
void addParagraphRanges(QByteArrayView text, const std::vector<std::pair<qint64, qint64>> &lines,
                        std::vector<StyledRange> &ranges)
{
    if (lines.size() < 2)
        return;
    struct Delimiter
    {
        qint64 at = 0;
        int length = 0;
        char c = 0;
        int line = 0;
        bool open = false;
        bool close = false;
    };
    std::vector<Delimiter> delimiters;
    for (int l = 0; l < int(lines.size()); ++l) {
        const auto [start, end] = lines[size_t(l)];
        for (qint64 i = start; i < end;) {
            const char c = text[i];
            if (c == '\\') {
                i += 2;
                continue;
            }
            if (c != '*' && c != '_' && c != '~' && c != '`') {
                ++i;
                continue;
            }
            qint64 run = i;
            while (run < end && text[run] == c)
                ++run;
            const int length = int(run - i);
            const char before = i > start ? text[i - 1] : ' ';
            const char after = run < end ? text[run] : ' ';
            Delimiter d{i, length, c, l, !isBlank(after), !isBlank(before)};
            if (c == '_') { // not inside words (snake_case)
                d.open = d.open && !isWordChar(before);
                d.close = d.close && !isWordChar(after);
            }
            if ((c == '~' && length != 2) || (c != '`' && length > 3))
                d.open = d.close = false;
            if (d.open || d.close || c == '`')
                delimiters.push_back(d);
            i = run;
        }
    }
    const auto add = [&](const Delimiter &open, const Delimiter &close, int length, quint8 style, TokenKind kind) {
        if (open.line == close.line)
            return; // the highlighter's
        ranges.push_back({open.at, open.at + length, TokenKind::Plain, StyleConceal});
        ranges.push_back({open.at + length, close.at, kind, style});
        ranges.push_back({close.at, close.at + length, TokenKind::Plain, StyleConceal});
    };
    // Code spans first: nothing inside them is markup.
    std::vector<Delimiter> rest;
    for (size_t i = 0; i < delimiters.size(); ++i) {
        if (delimiters[i].c != '`') {
            rest.push_back(delimiters[i]);
            continue;
        }
        size_t match = i + 1;
        while (match < delimiters.size() && !(delimiters[match].c == '`' && delimiters[match].length == delimiters[i].length))
            ++match;
        if (match >= delimiters.size())
            continue; // a lone backtick is text
        add(delimiters[i], delimiters[match], delimiters[i].length, StyleCode, TokenKind::Code);
        i = match;
    }
    // Emphasis: a closer takes the nearest opener of the same kind and length.
    std::vector<Delimiter> stack;
    for (const Delimiter &d : rest) {
        bool matched = false;
        if (d.close) {
            for (size_t k = stack.size(); k-- > 0;) {
                if (stack[k].c != d.c || stack[k].length != d.length)
                    continue;
                const quint8 style = d.c == '~'       ? StyleStrikethrough
                                     : d.length == 1 ? StyleItalic
                                     : d.length == 2 ? StyleBold
                                                     : quint8(StyleBold | StyleItalic);
                add(stack[k], d, d.length, style, TokenKind::Plain);
                stack.resize(k); // openers in between stay text
                matched = true;
                break;
            }
        }
        if (!matched && d.open)
            stack.push_back(d);
    }
}

} // namespace

StructureTree MarkdownFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    std::vector<int> open;   // sections from the outermost
    std::vector<int> levels; // heading level of each node
    qint64 contentEnd = 0;   // end of the last line with content
    qsizetype fence = 0;     // length of the open fence, 0 outside code blocks
    char fenceChar = 0;
    qint64 codeStart = -1;
    qint64 fenceLine = -1;
    qint64 commentStart = -1; // an HTML comment over several lines
    std::vector<int> details; // open <details> blocks (nodes)
    std::vector<std::pair<qint64, qint64>> paragraph; // its lines: emphasis may span them
    const auto endParagraph = [&] {
        addParagraphRanges(text, paragraph, tree.ranges);
        paragraph.clear();
    };

    const auto closeSections = [&](int level) {
        while (!open.empty() && levels[size_t(open.back())] >= level) {
            tree.nodes[size_t(open.back())].end = std::max(tree.nodes[size_t(open.back())].end, contentEnd);
            open.pop_back();
        }
    };
    const auto addHeading = [&](qint64 lineStart, qint64 lineEnd, qint64 nameStart, qint64 nameEnd, int level) {
        closeSections(level);
        StructureNode node;
        node.kind = StructureNode::Kind::Section;
        node.start = lineStart;
        node.end = lineEnd;
        node.nameStart = nameStart;
        node.nameLength = int(std::max<qint64>(0, nameEnd - nameStart));
        node.depth = int(open.size());
        if (!open.empty()) {
            node.parent = open.back();
            node.index = tree.nodes[size_t(open.back())].childCount++;
        }
        tree.nodes.push_back(node);
        levels.push_back(level);
        open.push_back(int(tree.nodes.size()) - 1);
    };

    for (qsizetype lineStart = 0; lineStart < text.size() && !cancelled;) {
        qsizetype lineEnd = text.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = text.size();
        const QByteArrayView line = text.sliced(lineStart, lineEnd - lineStart);
        const qsizetype next = lineEnd + 1;
        const qsizetype end = trimEnd(line);
        const qsizetype i = skipBlanks(line, 0);

        // Inside an HTML comment: nothing is Markdown until "-->".
        if (commentStart >= 0) {
            endParagraph();
            if (const qsizetype close = line.indexOf("-->"); close >= 0) {
                tree.ranges.push_back({commentStart, qint64(lineStart + close + 3), TokenKind::Comment, StyleConceal});
                commentStart = -1;
            }
            lineStart = next;
            continue;
        }
        // Fenced code blocks: nothing inside is Markdown.
        if (fence > 0) {
            endParagraph();
            const qsizetype closing = fenceAt(line, i);
            if (closing >= fence && line[i] == fenceChar && skipBlanks(line, i + closing) >= end) {
                if (codeStart < lineStart)
                    tree.ranges.push_back({codeStart, qint64(lineStart), TokenKind::Code, StyleCode});
                fence = 0;
            }
            contentEnd = lineStart + end;
            lineStart = next;
            continue;
        }
        if (const qsizetype opening = fenceAt(line, i); opening > 0 && !(line[i] == '`' && line.sliced(i + opening).contains('`'))) {
            endParagraph();
            fence = opening;
            fenceChar = line[i];
            codeStart = next;
            fenceLine = lineStart;
            contentEnd = lineStart + end;
            lineStart = next;
            continue;
        }
        if (i >= end) {
            endParagraph();
            lineStart = next;
            continue;
        }
        // "<!--" without "-->" on its line: a comment over the next lines (the line itself is
        // highlighted as usual up to it).
        if (const qsizetype at = openCommentAt(line.sliced(0, end)); at >= 0)
            commentStart = lineStart + at;
        // <details> blocks fold; their <summary> names them.
        if (const qsizetype tagEnd = detailsTagEnd(line.sliced(0, end), i); tagEnd > i) {
            StructureNode node;
            node.kind = StructureNode::Kind::Element;
            node.start = lineStart + i;
            node.end = lineStart + end;
            node.closed = false;
            node.parent = !details.empty() ? details.back() : open.empty() ? -1 : open.back();
            if (node.parent >= 0) {
                node.depth = tree.nodes[size_t(node.parent)].depth + 1;
                node.index = tree.nodes[size_t(node.parent)].childCount++;
            }
            tree.nodes.push_back(node);
            levels.push_back(7); // below every heading level: never closed by a heading
            details.push_back(int(tree.nodes.size()) - 1);
        }
        if (!details.empty()) {
            StructureNode &block = tree.nodes[size_t(details.back())];
            const QByteArray lower = line.sliced(0, end).toByteArray().toLower();
            if (const qsizetype summary = lower.indexOf("<summary>"); summary >= 0 && block.nameStart < 0) {
                const qsizetype close = lower.indexOf("</summary>", summary + 9);
                block.nameStart = lineStart + summary + 9;
                block.nameLength = int((close > 0 ? close : end) - (summary + 9));
            }
            if (const qsizetype close = lower.indexOf("</details>"); close >= 0) {
                block.end = lineStart + close + 10;
                block.closed = true;
                details.pop_back();
            }
        }

        if (const auto [level, textStart] = headingAt(line, i); level > 0) {
            qsizetype nameEnd = end;
            while (nameEnd > textStart && line[nameEnd - 1] == '#') // closing #s
                --nameEnd;
            while (nameEnd > textStart && isBlank(line[nameEnd - 1]))
                --nameEnd;
            endParagraph();
            addHeading(lineStart, lineStart + end, lineStart + textStart, lineStart + nameEnd, level);
            contentEnd = lineStart + end; // after closing the sections before: they end above this line
            lineStart = next;
            continue;
        }

        // A setext heading: this line, underlined by === or --- on the next one.
        if (next < text.size() && !itemAt(line) && line[i] != '|') {
            qsizetype underlineEnd = text.indexOf('\n', next);
            if (underlineEnd < 0)
                underlineEnd = text.size();
            if (const int level = setextLevel(text.sliced(next, underlineEnd - next)); level > 0) {
                endParagraph();
                const QByteArrayView underline = text.sliced(next, underlineEnd - next);
                addHeading(lineStart, next + trimEnd(underline), lineStart + i, lineStart + end, level);
                contentEnd = next + trimEnd(underline);
                tree.ranges.push_back({qint64(lineStart + i), qint64(lineStart + end), TokenKind::Heading, StyleBold,
                                       quint8(level)});
                lineStart = underlineEnd + 1;
                continue;
            }
        }

        // A list item, a quote line or a table row starts a block of its own; quote lines and
        // table rows are not joined with the next line.
        const auto item = itemAt(line);
        const bool row = line[i] == '|';
        if (item || row)
            endParagraph();
        paragraph.emplace_back(lineStart + i, lineStart + end);
        if ((item && item->quote) || row)
            endParagraph();
        contentEnd = lineStart + end;
        for (int section : open)
            tree.nodes[size_t(section)].end = contentEnd;
        lineStart = next;
    }
    endParagraph();
    if (commentStart >= 0) {
        tree.errors.push_back({commentStart, 4, message(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "The comment is not closed (-->)")),
                               SyntaxError::Severity::Warning});
        tree.ranges.push_back({commentStart, qint64(text.size()), TokenKind::Comment, StyleConceal});
    }
    for (const int open : details) {
        StructureNode &block = tree.nodes[size_t(open)];
        block.end = std::max(block.end, contentEnd);
        tree.errors.push_back({block.start, 9, message(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "<details> is not closed (</details>)")),
                               SyntaxError::Severity::Warning});
    }
    if (fence > 0) {
        tree.errors.push_back({fenceLine, 0, message(QT_TRANSLATE_NOOP("wplus::MarkdownFormat", "The code block is not closed"))});
        if (codeStart < text.size())
            tree.ranges.push_back({codeStart, qint64(text.size()), TokenKind::Code, StyleCode});
    }
    closeSections(0);
    std::sort(tree.ranges.begin(), tree.ranges.end(),
              [](const StyledRange &a, const StyledRange &b) { return a.start < b.start; });

    // Boxes and tables of the rendered view: fenced code (with its language), quotes
    // and tables; lines inside code blocks are nothing else.
    const BlockStyle style = blockStyle();
    struct Line
    {
        qsizetype start, end; // end: without blanks at the end
        QByteArrayView text;
    };
    std::vector<Line> lines;
    for (qsizetype lineStart = 0; lineStart < text.size() && !cancelled;) {
        qsizetype lineEnd = text.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = text.size();
        const QByteArrayView line = text.sliced(lineStart, lineEnd - lineStart);
        lines.push_back({lineStart, lineStart + trimEnd(line), line});
        if (const QByteArrayView note = footnoteDefinition(line); !note.isEmpty()) // a jump target for [^id]
            tree.symbols.push_back({Symbol::Kind::Field, QStringLiteral("^") + QString::fromUtf8(note.toByteArray()), {},
                                    qint64(lineStart + skipBlanks(line, 0)), -1});
        lineStart = lineEnd + 1;
    }
    for (size_t n = 0; n < lines.size() && !cancelled;) {
        const Line &line = lines[n];
        const qsizetype i = skipBlanks(line.text, 0);
        // Fenced code: from the opening to the closing fence (or the end).
        if (const qsizetype opening = fenceAt(line.text, i);
            opening > 0 && !(line.text[i] == '`' && line.text.sliced(i + opening).contains('`'))) {
            BlockDecoration block;
            block.kind = BlockDecoration::Kind::Code;
            block.start = line.start;
            const QByteArrayView info = line.text.sliced(i + opening);
            const qsizetype a = skipBlanks(info, 0);
            qsizetype b = a;
            while (b < info.size() && !isBlank(info[b]) && info[b] != '{' && info[b] != '\r')
                ++b;
            block.language = QString::fromUtf8(info.sliced(a, b - a)).toLower();
            size_t last = n + 1;
            while (last < lines.size()) {
                const qsizetype j = skipBlanks(lines[last].text, 0);
                const qsizetype closing = fenceAt(lines[last].text, j);
                if (closing >= opening && lines[last].text[j] == line.text[i] && skipBlanks(lines[last].text, j + closing) >= trimEnd(lines[last].text))
                    break;
                ++last;
            }
            last = std::min(last, lines.size() - 1);
            block.end = lines[last].end;
            if (style.codeBoxes) {
                block.background = style.codeBackground;
                block.border = style.codeBorder;
                block.padding = style.padding;
                tree.blocks.push_back(block);
            }
            n = last + 1;
            continue;
        }
        // A quote: lines starting with ">".
        if (i < line.text.size() && line.text[i] == '>') {
            size_t last = n;
            while (last + 1 < lines.size()) {
                const qsizetype j = skipBlanks(lines[last + 1].text, 0);
                if (j >= lines[last + 1].text.size() || lines[last + 1].text[j] != '>')
                    break;
                ++last;
            }
            if (style.quoteBoxes) {
                BlockDecoration block;
                block.kind = BlockDecoration::Kind::Quote;
                block.start = line.start;
                block.end = lines[last].end;
                block.background = style.quoteBackground;
                block.border = style.quoteBorder;
                block.padding = style.padding;
                if (const int alert = alertAt(line.text, skipBlanks(line.text, i + 1)); alert >= 0)
                    std::tie(block.background, block.border) = alertColors(alert);
                tree.blocks.push_back(block);
            }
            n = last + 1;
            continue;
        }
        // A table: a row with "|", a separator row, more rows with "|".
        if (n + 1 < lines.size() && line.text.contains('|')) {
            std::vector<quint8> alignments = tableSeparator(lines[n + 1].text);
            const auto header = tableCells(line.text);
            // Also a line of dashes alone ("-------", no pipes) under a row with pipes: not GFM
            // (there it would be a heading), but meant as a table (user, 2026-11-14).
            if (alignments.size() == 1 && header.size() > 1 && !lines[n + 1].text.contains('|'))
                alignments.assign(header.size(), 0);
            if (!alignments.empty() && header.size() == alignments.size()) {
                size_t last = n + 1;
                while (last + 1 < lines.size() && lines[last + 1].text.contains('|')
                       && skipBlanks(lines[last + 1].text, 0) < trimEnd(lines[last + 1].text))
                    ++last;
                BlockDecoration block;
                block.kind = BlockDecoration::Kind::Table;
                block.start = line.start;
                block.end = lines[last].end;
                block.alignments = alignments;
                block.columns.assign(alignments.size(), 3);
                for (size_t r = n; r <= last; ++r) {
                    if (r == n + 1)
                        continue; // the separator
                    const auto cells = tableCells(lines[r].text);
                    for (size_t c = 0; c < cells.size() && c < block.columns.size(); ++c)
                        block.columns[c] = std::max(block.columns[c],
                                                    characters(lines[r].text.sliced(cells[c].first, cells[c].second - cells[c].first)));
                }
                if (style.tables) {
                    block.border = style.tableBorder;
                    block.headerBackground = style.tableHeader;
                    block.padding = style.padding;
                    tree.blocks.push_back(block);
                }
                n = last + 1;
                continue;
            }
        }
        ++n;
    }
    return tree;
}

void MarkdownFormat::setBlockStyle(const BlockStyle &style)
{
    QMutexLocker lock(&m_styleMutex);
    m_style = style;
}

MarkdownFormat::BlockStyle MarkdownFormat::blockStyle() const
{
    QMutexLocker lock(&m_styleMutex);
    return m_style;
}

std::optional<TypingAction> MarkdownFormat::newline(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const auto item = itemAt(before);
    if (!item || before.size() < item->markerEnd)
        return std::nullopt; // a plain line: the editor keeps the indentation
    const QByteArray lineEnding = context.lineEnding.toByteArray();
    const QByteArray indent = before.first(item->indent).toByteArray();

    // Ctrl+Enter: a new line in the same item, aligned with its text.
    if (context.softBreak) {
        if (item->quote)
            return TypingAction{lineEnding + indent + "> ", -1, 0, 0};
        return TypingAction{lineEnding + QByteArray(item->contentStart, ' '), -1, 0, 0};
    }

    // An empty item: Enter ends the list (or quote) and removes the empty marker.
    qsizetype restEnd = context.after.indexOf('\n');
    QByteArrayView rest = restEnd < 0 ? context.after : context.after.first(restEnd);
    while (!rest.isEmpty() && (isBlank(rest.back()) || rest.back() == '\r'))
        rest.chop(1);
    const bool empty = skipBlanks(before, std::min(item->contentStart, before.size())) >= before.size() && rest.isEmpty();
    if (empty)
        return TypingAction{QByteArray(), -1, 0, before.size()};

    // A new item: the next number, the same bullet, an open task box.
    QByteArray marker;
    if (item->quote)
        marker = ">";
    else if (item->ordered)
        marker = QByteArray::number(item->number + 1) + item->delimiter;
    else
        marker = QByteArray(1, item->delimiter);
    QByteArray text = lineEnding + indent + marker + ' ';
    if (item->taskBox >= 0)
        text += "[ ] ";
    return TypingAction{text, -1, 0, 0};
}

std::optional<TypingAction> MarkdownFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    const bool free = next == 0 || next == '\r' || next == '\n' || isBlank(next) || next == ')' || next == ']';
    if (character == U'[' && free)
        return TypingAction{"[]", 1, 0, 0};
    if (character == U'(' && context.before.endsWith(']') && free)
        return TypingAction{"()", 1, 0, 0};
    if ((character == U']' || character == U')') && next == char(character))
        return TypingAction{QByteArray(1, char(character)), -1, 1, 0};
    return std::nullopt;
}

std::optional<TypingAction> MarkdownFormat::backspace(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    if (before.endsWith('[') && context.after.startsWith(']'))
        return TypingAction{QByteArray(), -1, 1, 1};
    if (before.endsWith('(') && context.after.startsWith(')'))
        return TypingAction{QByteArray(), -1, 1, 1};
    // Right after the marker of an empty item: the marker goes, the indentation stays.
    const auto item = itemAt(before);
    if (item && before.size() == item->contentStart && item->contentStart > item->indent)
        return TypingAction{QByteArray(), -1, 0, before.size() - item->indent};
    return std::nullopt;
}

std::optional<LinkSpan> MarkdownFormat::linkAt(QByteArrayView line, qsizetype offset) const
{
    const qsizetype end = trimEnd(line);
    for (qsizetype i = 0; i < end;) {
        const char c = line[i];
        if (c == '`') { // no links inside code
            qsizetype run = i;
            while (run < end && line[run] == '`')
                ++run;
            const qsizetype close = line.sliced(0, end).indexOf(line.sliced(i, run - i), run);
            i = close > run ? close + (run - i) : run;
            continue;
        }
        if (const qsizetype note = footnoteEnd(line, i, end); note > 0) {
            if (offset >= i && offset < note && !(note < end && line[note] == ':'))
                return LinkSpan{i, note - i, QStringLiteral("#") + QString::fromUtf8(line.sliced(i + 1, note - 2 - i).toByteArray())};
            i = note;
            continue;
        }
        if (c == '[' || (c == '!' && i + 1 < end && line[i + 1] == '[')) {
            if (const auto link = wplus::linkAt(line, c == '!' ? i + 1 : i, end)) {
                if (offset >= i && offset < link->end)
                    return LinkSpan{i, link->end - i,
                                    QString::fromUtf8(line.sliced(link->targetStart, link->targetEnd - link->targetStart)
                                                          .toByteArray())
                                        .remove(QLatin1Char('<'))
                                        .remove(QLatin1Char('>'))};
                i = link->end;
                continue;
            }
        }
        if (c == '<') {
            const qsizetype close = line.sliced(0, end).indexOf('>', i + 1);
            const QByteArrayView inside = close > i ? line.sliced(i + 1, close - i - 1) : QByteArrayView();
            if (!inside.isEmpty() && !inside.contains(' ') && (inside.contains(':') || inside.contains('@'))) {
                if (offset >= i && offset <= close) {
                    QString target = QString::fromUtf8(inside.toByteArray());
                    if (!target.contains(QLatin1Char(':')))
                        target.prepend(QStringLiteral("mailto:"));
                    return LinkSpan{i, close + 1 - i, target};
                }
                i = close + 1;
                continue;
            }
        }
        if (const qsizetype urlStop = urlEnd(line, i, end); urlStop > i) {
            if (offset >= i && offset < urlStop) {
                QString target = QString::fromUtf8(line.sliced(i, urlStop - i).toByteArray());
                if (target.startsWith(QStringLiteral("www.")))
                    target.prepend(QStringLiteral("https://"));
                return LinkSpan{i, urlStop - i, target};
            }
            i = urlStop;
            continue;
        }
        ++i;
    }
    return std::nullopt;
}

void MarkdownFormat::inlineObjects(QByteArrayView line, std::vector<InlineObject> &objects) const
{
    const qsizetype end = trimEnd(line);
    qsizetype i = skipBlanks(line, 0);
    if (i >= end || fenceAt(line, i))
        return;
    // A table of contents (GitLab, Azure DevOps and others): [[TOC]], [[_TOC_]] or [TOC] alone on its line.
    const QByteArrayView marker = line.sliced(i, end - i);
    if (marker.compare("[[TOC]]", Qt::CaseInsensitive) == 0 || marker.compare("[[_TOC_]]", Qt::CaseInsensitive) == 0
        || marker.compare("[TOC]", Qt::CaseInsensitive) == 0) {
        InlineObject contents;
        contents.kind = InlineObject::Kind::Contents;
        contents.start = i;
        contents.length = end - i;
        objects.push_back(contents);
        return;
    }
    if (isRule(line, i) || setextLevel(line) == 1) { // also the underline of a setext heading
        InlineObject rule;
        rule.kind = InlineObject::Kind::Rule;
        rule.start = i;
        rule.length = end - i;
        objects.push_back(rule);
        return;
    }
    while (i < end && line[i] == '>')
        i = skipBlanks(line, i + 1);
    if (const auto item = itemAt(line.sliced(0, end)); item && !item->quote && item->markerEnd > i) {
        if (item->taskBox >= 0) {
            InlineObject box;
            box.kind = InlineObject::Kind::Checkbox;
            box.start = item->taskBox;
            box.length = 3;
            box.checked = line[item->taskBox + 1] != ' ';
            box.toggled = box.checked ? "[ ]" : "[x]";
            objects.push_back(box);
        } else if (!item->ordered) {
            InlineObject bullet;
            bullet.kind = InlineObject::Kind::Bullet;
            bullet.start = item->indent;
            bullet.length = 1;
            objects.push_back(bullet);
        }
        i = item->contentStart;
    }
    for (; i < end;) {
        const char c = line[i];
        if (c == '`') { // nothing inside code
            qsizetype run = i;
            while (run < end && line[run] == '`')
                ++run;
            const qsizetype close = line.sliced(0, end).indexOf(line.sliced(i, run - i), run);
            i = close > run ? close + (run - i) : run;
            continue;
        }
        if (c == '\\') {
            i += 2;
            continue;
        }
        if (c == '<' && end - i >= 9 && line.sliced(i, 9).compare("<summary>", Qt::CaseInsensitive) == 0) {
            InlineObject marker; // the <summary> tag shows as the block's triangle
            marker.kind = InlineObject::Kind::Text;
            marker.start = i;
            marker.length = 9;
            marker.text = QStringLiteral("\u25B8 ");
            objects.push_back(marker);
            i += 9;
            continue;
        }
        QString emoji;
        if (const qsizetype stop = c == ':' ? emojiEnd(line, i, end, &emoji) : -1; stop > i) {
            InlineObject text;
            text.kind = InlineObject::Kind::Text;
            text.start = i;
            text.length = stop - i;
            text.text = emoji;
            objects.push_back(text);
            i = stop;
            continue;
        }
        if (c == '!' && i + 1 < end && line[i + 1] == '[') {
            if (const auto link = wplus::linkAt(line, i + 1, end)) {
                const qsizetype stop = attributesEnd(line, link->end, end);
                const QByteArrayView attributes = line.sliced(link->end, stop - link->end);
                InlineObject image;
                image.kind = InlineObject::Kind::Image;
                image.start = i;
                image.length = stop - i;
                image.source = QString::fromUtf8(line.sliced(link->targetStart, link->targetEnd - link->targetStart)
                                                     .toByteArray())
                                   .remove(QLatin1Char('<'))
                                   .remove(QLatin1Char('>'));
                image.text = QString::fromUtf8(line.sliced(link->textStart, link->textEnd - link->textStart).toByteArray());
                image.width = pixels(attribute(attributes, "width"));
                image.height = pixels(attribute(attributes, "height"));
                objects.push_back(image);
                i = stop;
                continue;
            }
        }
        if (const qsizetype tagEnd = c == '<' ? imageTagEnd(line, i, end) : -1; tagEnd > i) {
            const QByteArrayView tag = line.sliced(i, tagEnd - i);
            InlineObject image;
            image.kind = InlineObject::Kind::Image;
            image.start = i;
            image.length = tagEnd - i;
            image.source = QString::fromUtf8(attribute(tag, "src"));
            image.text = QString::fromUtf8(attribute(tag, "alt"));
            image.width = pixels(attribute(tag, "width"));
            image.height = pixels(attribute(tag, "height"));
            if (!image.source.isEmpty())
                objects.push_back(image);
            i = tagEnd;
            continue;
        }
        ++i;
    }
}

LineFormat MarkdownFormat::lineFormat(QByteArrayView line) const
{
    LineFormat format;
    const qsizetype end = trimEnd(line);
    const qsizetype first = skipBlanks(line, 0);
    if (first >= end || fenceAt(line, first))
        return format;
    const auto item = itemAt(line.sliced(0, end));
    if (!item)
        return format;
    format.hangingIndent = item->contentStart;
    if (!item->quote) {
        format.markerEnd = item->contentStart;
        format.spacing = 0.2;
    }
    return format;
}

std::optional<QByteArray> MarkdownFormat::resizedImage(QByteArrayView markup, int width) const
{
    if (width <= 0)
        return std::nullopt;
    const QByteArray size = QByteArray::number(width);
    if (markup.startsWith("<")) { // <img ...>: set the width, drop the height (keeps the aspect ratio)
        QByteArray tag = markup.toByteArray();
        for (const QByteArray &name : {QByteArray("width"), QByteArray("height")}) {
            for (qsizetype at = tag.indexOf(name); at >= 0; at = tag.indexOf(name, at + 1)) {
                if (at == 0 || !isBlank(tag[at - 1]))
                    continue;
                qsizetype stop = skipBlanks(tag, at + name.size());
                if (stop >= tag.size() || tag[stop] != '=')
                    continue;
                stop = skipBlanks(tag, stop + 1);
                if (stop < tag.size() && (tag[stop] == '"' || tag[stop] == '\'')) {
                    const qsizetype close = tag.indexOf(tag[stop], stop + 1);
                    stop = close > stop ? close + 1 : tag.size() - 1;
                } else {
                    while (stop < tag.size() && !isBlank(tag[stop]) && tag[stop] != '>' && tag[stop] != '/')
                        ++stop;
                }
                qsizetype from = at;
                while (from > 0 && isBlank(tag[from - 1]))
                    --from;
                tag.remove(from, stop - from);
                break;
            }
        }
        qsizetype close = tag.lastIndexOf('>');
        if (close > 0 && tag[close - 1] == '/')
            --close;
        while (close > 0 && isBlank(tag[close - 1]))
            --close;
        tag.insert(close, " width=\"" + size + '"');
        return tag;
    }
    if (!markup.startsWith("!["))
        return std::nullopt;
    const auto link = wplus::linkAt(markup, 1, markup.size());
    if (!link)
        return std::nullopt;
    return markup.sliced(0, link->end).toByteArray() + "{width=" + size + '}';
}

QString MarkdownFormat::path(const StructureTree &tree, int node,
                             const std::function<QByteArray(qint64, qint64)> &read) const
{
    QStringList parts;
    for (int i = node; i >= 0; i = tree.nodes[size_t(i)].parent) {
        const StructureNode &current = tree.nodes[size_t(i)];
        if (current.kind == StructureNode::Kind::Section || (current.kind == StructureNode::Kind::Element && current.nameStart >= 0))
            parts.prepend(QString::fromUtf8(read(current.nameStart, current.nameLength)).trimmed());
    }
    return parts.join(QStringLiteral(" › "));
}

QString MarkdownPlugin::name() const
{
    return tr("Markdown");
}

QString MarkdownPlugin::description() const
{
    return tr("Formatting, headings, lists and links for Markdown files.");
}

void MarkdownPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    // The style of code blocks, quotes and tables (Preferences > Plugins > Markdown).
    MarkdownFormat::BlockStyle style;
    const auto color = [&](const char *key, const QColor &fallback) {
        const QColor stored(host.value(QLatin1String(key)).toString());
        return stored.isValid() ? stored : fallback;
    };
    style.codeBoxes = host.value(QStringLiteral("codeBoxes"), style.codeBoxes).toBool();
    style.quoteBoxes = host.value(QStringLiteral("quoteBoxes"), style.quoteBoxes).toBool();
    style.tables = host.value(QStringLiteral("tables"), style.tables).toBool();
    style.codeBackground = color("codeBackground", style.codeBackground);
    style.codeBorder = color("codeBorder", style.codeBorder);
    style.quoteBackground = color("quoteBackground", style.quoteBackground);
    style.quoteBorder = color("quoteBorder", style.quoteBorder);
    style.tableBorder = color("tableBorder", style.tableBorder);
    style.tableHeader = color("tableHeader", style.tableHeader);
    style.padding = std::clamp(host.value(QStringLiteral("padding"), style.padding).toInt(), 0, 40);
    m_format.setBlockStyle(style);
    host.addFormat(&m_format);
}

void MarkdownPlugin::setBlockStyle(const MarkdownFormat::BlockStyle &style)
{
    m_format.setBlockStyle(style);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("codeBoxes"), style.codeBoxes);
    m_host->setValue(QStringLiteral("quoteBoxes"), style.quoteBoxes);
    m_host->setValue(QStringLiteral("tables"), style.tables);
    m_host->setValue(QStringLiteral("codeBackground"), style.codeBackground.name());
    m_host->setValue(QStringLiteral("codeBorder"), style.codeBorder.name());
    m_host->setValue(QStringLiteral("quoteBackground"), style.quoteBackground.name());
    m_host->setValue(QStringLiteral("quoteBorder"), style.quoteBorder.name());
    m_host->setValue(QStringLiteral("tableBorder"), style.tableBorder.name());
    m_host->setValue(QStringLiteral("tableHeader"), style.tableHeader.name());
    m_host->setValue(QStringLiteral("padding"), style.padding);
    // Open Markdown documents are analyzed again (the blocks carry the colors).
    m_host->removeFormat(&m_format);
    m_host->addFormat(&m_format);
}

namespace {

// The host's color button (plugin API 1.32): property "color".
QColor colorOf(const QWidget *button)
{
    return button->property("color").value<QColor>();
}

// Without a host (not started yet): a plain button that only keeps the color.
QWidget *colorButton(PluginHost *host, const QColor &color, QWidget *parent)
{
    if (host)
        return host->createColorButton(color, false, parent);
    auto *button = new QPushButton(color.name().toUpper(), parent);
    button->setProperty("color", color);
    return button;
}

class MarkdownSettingsPage : public QWidget, public PluginSettingsPage
{
    Q_OBJECT

public:
    MarkdownSettingsPage(MarkdownPlugin *plugin, QWidget *parent)
        : QWidget(parent)
        , m_plugin(plugin)
    {
        const MarkdownFormat::BlockStyle style = plugin->format().blockStyle();
        m_codeBoxes = new QCheckBox(tr("Code blocks in a box"), this);
        m_codeBoxes->setObjectName(QStringLiteral("markdownCodeBoxes"));
        m_codeBoxes->setChecked(style.codeBoxes);
        m_quoteBoxes = new QCheckBox(tr("Quotes in a box"), this);
        m_quoteBoxes->setObjectName(QStringLiteral("markdownQuoteBoxes"));
        m_quoteBoxes->setChecked(style.quoteBoxes);
        m_tables = new QCheckBox(tr("Tables with columns and a grid"), this);
        m_tables->setObjectName(QStringLiteral("markdownTables"));
        m_tables->setChecked(style.tables);
        m_codeBackground = colorButton(plugin->host(), style.codeBackground, this);
        m_codeBorder = colorButton(plugin->host(), style.codeBorder, this);
        m_quoteBackground = colorButton(plugin->host(), style.quoteBackground, this);
        m_quoteBorder = colorButton(plugin->host(), style.quoteBorder, this);
        m_tableBorder = colorButton(plugin->host(), style.tableBorder, this);
        m_tableHeader = colorButton(plugin->host(), style.tableHeader, this);
        m_padding = new QSpinBox(this);
        m_padding->setObjectName(QStringLiteral("markdownPadding"));
        m_padding->setRange(0, 40);
        m_padding->setSuffix(tr(" px"));
        m_padding->setValue(style.padding);

        auto *code = new QGroupBox(tr("Code blocks"), this);
        auto *codeForm = new QFormLayout(code);
        codeForm->addRow(m_codeBoxes);
        codeForm->addRow(tr("Background:"), m_codeBackground);
        codeForm->addRow(tr("Border:"), m_codeBorder);
        auto *quote = new QGroupBox(tr("Quotes"), this);
        auto *quoteForm = new QFormLayout(quote);
        quoteForm->addRow(m_quoteBoxes);
        quoteForm->addRow(tr("Background:"), m_quoteBackground);
        quoteForm->addRow(tr("Border:"), m_quoteBorder);
        auto *table = new QGroupBox(tr("Tables"), this);
        auto *tableForm = new QFormLayout(table);
        tableForm->addRow(m_tables);
        tableForm->addRow(tr("Grid:"), m_tableBorder);
        tableForm->addRow(tr("Header row:"), m_tableHeader);
        auto *spacing = new QFormLayout;
        spacing->addRow(tr("Space inside boxes and cells:"), m_padding);
        auto *note = new QLabel(tr("Shown in the formatted view (View > Formatted View) and when "
                                   "printing. The block with the cursor shows its markup, so it can be edited. Code "
                                   "blocks are highlighted in the language named after the opening fence (```json)."),
                                this);
        note->setWordWrap(true);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(code);
        layout->addWidget(quote);
        layout->addWidget(table);
        layout->addLayout(spacing);
        layout->addWidget(note);
        layout->addStretch();
    }

    QWidget *widget() override { return this; }

    void apply() override
    {
        MarkdownFormat::BlockStyle style;
        style.codeBoxes = m_codeBoxes->isChecked();
        style.quoteBoxes = m_quoteBoxes->isChecked();
        style.tables = m_tables->isChecked();
        style.codeBackground = colorOf(m_codeBackground);
        style.codeBorder = colorOf(m_codeBorder);
        style.quoteBackground = colorOf(m_quoteBackground);
        style.quoteBorder = colorOf(m_quoteBorder);
        style.tableBorder = colorOf(m_tableBorder);
        style.tableHeader = colorOf(m_tableHeader);
        style.padding = m_padding->value();
        if (!(style == m_plugin->format().blockStyle()))
            m_plugin->setBlockStyle(style);
    }

private:
    MarkdownPlugin *m_plugin;
    QCheckBox *m_codeBoxes;
    QCheckBox *m_quoteBoxes;
    QCheckBox *m_tables;
    QWidget *m_codeBackground;
    QWidget *m_codeBorder;
    QWidget *m_quoteBackground;
    QWidget *m_quoteBorder;
    QWidget *m_tableBorder;
    QWidget *m_tableHeader;
    QSpinBox *m_padding;
};

} // namespace

PluginSettingsPage *MarkdownPlugin::createSettingsPage(QWidget *parent)
{
    return new MarkdownSettingsPage(this, parent);
}

void MarkdownPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus

#include "MarkdownPlugin.moc"
