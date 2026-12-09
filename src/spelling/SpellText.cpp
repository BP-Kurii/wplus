#include "SpellText.h"

#include "core/LineDecoder.h"

#include <QCoreApplication>

#include <functional>

namespace wplus {

namespace {

enum class Segment : quint8 { None, Prose, String, Comment, Masked };

bool isQuote(QChar c)
{
    return c == u'"' || c == u'\'' || c == u'`';
}

bool isCjk(QChar c)
{
    switch (c.script()) {
    case QChar::Script_Han:
    case QChar::Script_Hiragana:
    case QChar::Script_Katakana:
    case QChar::Script_Hangul:
    case QChar::Script_Bopomofo:
        return true;
    default:
        return false;
    }
}

bool isApostrophe(QChar c)
{
    return c == u'\'' || c == QChar(0x2019);
}

// Punctuation trimmed from both ends of a chunk before it is judged.
bool isEdgePunctuation(QChar c)
{
    static const QString chars = QStringLiteral(".,;:!?\"'()[]«»„“”‚‘’¿¡…-–—*_~");
    return chars.contains(c);
}

// A whitespace-separated piece that is code or a reference, not a word of text.
bool looksLikeCode(QStringView chunk, bool skipCapitals)
{
    if (chunk.contains(u"://") || chunk.startsWith(u"www.") || chunk.contains(u'@') || chunk.contains(u"::")
        || chunk.contains(u"->") || chunk.contains(u"=>"))
        return true;
    const QChar first = chunk.front();
    if (first == u'$' || first == u'%' || first == u'#' || first == u'&' || first == u'\\' || first == u'/')
        return true;
    bool lower = false;
    bool upperAfterLower = false;
    bool letters = false;
    bool anyLower = false;
    for (qsizetype i = 0; i < chunk.size(); ++i) {
        const QChar c = chunk[i];
        if (c.isDigit() || c == u'_' || c == u'{' || c == u'}' || c == u'<' || c == u'>' || c == u'[' || c == u']'
            || c == u'=' || c == u'|' || c == u'\\' || c == u'/' || c == u'$' || c == u'%' || c == u'^' || c == u'`'
            || c == u'#' || c == u'&' || c == u'+' || c == u'(' || c == u')')
            return true;
        if (c == u'.' && i > 0 && i + 1 < chunk.size() && chunk[i - 1].isLetter() && chunk[i + 1].isLetter())
            return true; // obj.method, file.txt
        if (c.isLetter()) {
            letters = true;
            if (c.isUpper() && lower)
                upperAfterLower = true; // camelCase, iPhone
            lower = c.isLower();
            anyLower = anyLower || lower;
        }
    }
    if (!letters || upperAfterLower)
        return true;
    return skipCapitals && !anyLower && chunk.size() > 1;
}

bool isHex(QChar c)
{
    return c.isDigit() || (c.toLower() >= u'a' && c.toLower() <= u'f');
}

// The escape sequence at `i` (a backslash) in a string of code: its length, or 0 if the
// backslash is not an escape (then it is a path separator, as in "datenbank\update.php").
qsizetype escapeLength(QStringView text, qsizetype i)
{
    if (i + 1 >= text.size())
        return 0;
    const QChar next = text[i + 1];
    if (QStringView(u"ntr\"'\\0bfv").contains(next))
        return 2;
    const auto hexRun = [&](qsizetype from, qsizetype count) {
        for (qsizetype k = from; k < from + count; ++k) {
            if (k >= text.size() || !isHex(text[k]))
                return false;
        }
        return true;
    };
    if (next == u'x' && hexRun(i + 2, 2))
        return 4;
    if (next == u'u' && hexRun(i + 2, 4))
        return 6;
    return 0;
}

// A piece between spaces that is a path or a file: "$ROOTDIR\aidtemp\", "C:\Temp",
// "datenbank\update_masterdb.php", "./build", "~/x". Skipped as a whole; the rest of the
// text around it is still checked.
bool looksLikePath(QStringView chunk)
{
    if (chunk.isEmpty())
        return false;
    const QChar first = chunk.front();
    if (first == u'$' || first == u'%' || first == u'~')
        return true;
    if (chunk.size() >= 3 && first.isLetter() && chunk[1] == u':' && (chunk[2] == u'\\' || chunk[2] == u'/'))
        return true; // a drive
    bool separator = false;
    for (qsizetype i = 0; i < chunk.size(); ++i) {
        if (chunk[i] == u'/') {
            separator = true;
        } else if (chunk[i] == u'\\') {
            const qsizetype escape = escapeLength(chunk, i);
            if (escape == 0)
                return true; // "\d", "\a" followed by a name, a trailing backslash: a path
            i += escape - 1;
        }
    }
    if (!separator)
        return false;
    // "src/main.cpp": a file name with an extension in the last part.
    const qsizetype slash = chunk.lastIndexOf(u'/');
    const qsizetype dot = chunk.lastIndexOf(u'.');
    return dot > slash && dot + 1 < chunk.size() && chunk[dot + 1].isLetterOrNumber();
}

// An option of a command line: "/C", "-f", "--force".
bool isOption(QStringView text, qsizetype at)
{
    if (at >= text.size() || (text[at] != u'-' && text[at] != u'/'))
        return false;
    qsizetype k = at + 1;
    if (k < text.size() && text[k] == u'-')
        ++k;
    return k < text.size() && text[k].isLetter();
}

} // namespace

SpellScope spellScopeFor(const QString &formatId)
{
    SpellScope scope;
    scope.plainIsText = formatId.isEmpty() || formatId == QLatin1String("text") || formatId == QLatin1String("markdown")
                        || formatId == QLatin1String("xml") || formatId == QLatin1String("html");
    return scope;
}

namespace {

QString grammarText(const char *source)
{
    return QCoreApplication::translate("wplus::Grammar", source);
}

// Words after which a "." does not end the sentence (German and English, lower case, without the dot).
bool isAbbreviation(QStringView word)
{
    static const QStringList known{
        QStringLiteral("z"),   QStringLiteral("b"),    QStringLiteral("d"),    QStringLiteral("h"),
        QStringLiteral("u"),   QStringLiteral("a"),    QStringLiteral("o"),    QStringLiteral("s"),
        QStringLiteral("bzw"), QStringLiteral("ca"),   QStringLiteral("usw"),  QStringLiteral("etc"),
        QStringLiteral("evtl"), QStringLiteral("ggf"), QStringLiteral("inkl"), QStringLiteral("zzgl"),
        QStringLiteral("bspw"), QStringLiteral("vgl"), QStringLiteral("sog"),  QStringLiteral("nr"),
        QStringLiteral("dr"),  QStringLiteral("hr"),   QStringLiteral("fr"),   QStringLiteral("str"),
        QStringLiteral("abs"), QStringLiteral("abb"),  QStringLiteral("tel"),  QStringLiteral("max"),
        QStringLiteral("min"), QStringLiteral("mio"),  QStringLiteral("mrd"),  QStringLiteral("ff"),
        QStringLiteral("e"),   QStringLiteral("g"),    QStringLiteral("i"),    QStringLiteral("vs"),
        QStringLiteral("mr"),  QStringLiteral("mrs"),  QStringLiteral("ms"),   QStringLiteral("st"),
        QStringLiteral("no"),  QStringLiteral("approx"), QStringLiteral("incl"), QStringLiteral("cf"),
        QStringLiteral("jan"), QStringLiteral("feb"),  QStringLiteral("aug"),  QStringLiteral("sept"),
        QStringLiteral("okt"), QStringLiteral("oct"),  QStringLiteral("nov"),  QStringLiteral("dez"),
        QStringLiteral("dec"),
    };
    return known.contains(word.toString().toLower());
}

// Repeated words that are right: "dass die die Antwort kennen", "das das Haus".
bool repeatIsRight(QStringView word)
{
    static const QStringList right{QStringLiteral("das"), QStringLiteral("die"), QStringLiteral("der"),
                                   QStringLiteral("dem"), QStringLiteral("den"), QStringLiteral("des"),
                                   QStringLiteral("sie"), QStringLiteral("had"), QStringLiteral("that")};
    return right.contains(word.toString().toLower());
}

bool isWordChar(QChar c)
{
    return c.isLetter() || c.isMark() || c == u'\'' || c == QChar(0x2019);
}

// The rules on text[from, to): a stretch of prose without placeholders or escapes.
void grammarIn(const QString &text, qsizetype from, qsizetype to, const std::vector<qint32> &offsets,
               std::vector<GrammarIssue> &issues)
{
    const auto issue = [&](qsizetype a, qsizetype b, const char *message, const QString &replacement, const char *fix) {
        issues.push_back({offsets[size_t(a)], offsets[size_t(b)] - offsets[size_t(a)], grammarText(message), replacement,
                          grammarText(fix)});
    };
    qsizetype previousStart = -1; // the last word, for repeated words
    qsizetype previousEnd = -1;
    for (qsizetype i = from; i < to;) {
        const QChar c = text[i];
        if (isWordChar(c) && c != u'\'') {
            qsizetype end = i;
            while (end < to && (isWordChar(text[end]) || (text[end] == u'-' && end + 1 < to && text[end + 1].isLetter())))
                ++end;
            // Repeated word: only spaces between, the same letters.
            if (previousEnd >= 0 && end - i >= 2 && i > previousEnd
                && std::all_of(text.begin() + previousEnd, text.begin() + i, [](QChar s) { return s == u' '; })
                && QStringView(text).mid(previousStart, previousEnd - previousStart).compare(QStringView(text).mid(i, end - i), Qt::CaseInsensitive) == 0
                && !repeatIsRight(QStringView(text).mid(i, end - i)))
                issue(previousEnd, end, QT_TRANSLATE_NOOP("wplus::Grammar", "Repeated word"), QString(),
                      QT_TRANSLATE_NOOP("wplus::Grammar", "Remove the second one"));
            previousStart = i;
            previousEnd = end;
            i = end;
            continue;
        }
        if (c == u' ') {
            qsizetype end = i;
            while (end < to && text[end] == u' ')
                ++end;
            const bool between = i > from && end < to && !text[i - 1].isSpace() && !text[end].isSpace();
            // A space before "," "." ";" (not before "...", not before a number like " .5").
            if (i > from && end < to && (text[end] == u',' || text[end] == u';' || text[end] == u'.') && isWordChar(text[i - 1])
                && !(text[end] == u'.' && end + 1 < to && (text[end + 1] == u'.' || text[end + 1].isDigit())))
                issue(i, end, QT_TRANSLATE_NOOP("wplus::Grammar", "No space before a punctuation mark"), QString(),
                      QT_TRANSLATE_NOOP("wplus::Grammar", "Remove the space"));
            else if (between && end - i >= 2)
                issue(i, end, QT_TRANSLATE_NOOP("wplus::Grammar", "Two spaces"), QStringLiteral(" "),
                      QT_TRANSLATE_NOOP("wplus::Grammar", "One space"));
            i = end;
            continue;
        }
        // No space after "," or ";" between words: "Hallo,Welt" (not "1,5").
        if ((c == u',' || c == u';') && i > from && i + 1 < to && text[i - 1].isLetter() && text[i + 1].isLetter()) {
            issue(i, i + 1, QT_TRANSLATE_NOOP("wplus::Grammar", "A space is missing after the punctuation mark"),
                  QString(c) + QLatin1Char(' '), QT_TRANSLATE_NOOP("wplus::Grammar", "Add a space"));
            ++i;
            continue;
        }
        // Doubled ",," or ".." (but "..." is an ellipsis).
        if ((c == u',' || c == u'.') && i + 1 < to && text[i + 1] == c && !(i + 2 < to && text[i + 2] == c)
            && !(i > from && text[i - 1] == c)) {
            issue(i, i + 2, QT_TRANSLATE_NOOP("wplus::Grammar", "Doubled punctuation mark"), QString(c),
                  QT_TRANSLATE_NOOP("wplus::Grammar", "Only one"));
            i += 2;
            continue;
        }
        // The end of a sentence followed by a small letter: "Ende. dann".
        if ((c == u'.' || c == u'!' || c == u'?') && i > from) {
            qsizetype next = i + 1;
            while (next < to && text[next] == u' ')
                ++next;
            const bool ellipsis = (i + 1 < to && text[i + 1] == u'.') || text[i - 1] == u'.';
            bool sentenceEnd = next > i + 1 && next < to && text[next].isLower() && !ellipsis;
            if (sentenceEnd && c == u'.') {
                // Not after an abbreviation ("z. B. das", "e.g. this") or an ordinal ("1. mal").
                qsizetype w = i;
                while (w > from && (text[w - 1].isLetterOrNumber()))
                    --w;
                const QStringView before = QStringView(text).mid(w, i - w);
                if (before.isEmpty() || before.front().isDigit() || isAbbreviation(before)
                    || (w > from && text[w - 1] == u'.'))
                    sentenceEnd = false;
            }
            if (sentenceEnd)
                issue(next, next + 1, QT_TRANSLATE_NOOP("wplus::Grammar", "A sentence starts with a capital letter"),
                      text[next].toUpper(), QT_TRANSLATE_NOOP("wplus::Grammar", "Capital letter"));
            previousEnd = -1; // no repeated word across a sentence
            ++i;
            continue;
        }
        if (!c.isLetterOrNumber())
            previousEnd = -1; // "der, der" is no repeated word
        ++i;
    }
}

} // namespace

// Words and grammar of a line: one pass over its text runs (defined below).
void analyzeLine(QByteArrayView bytes, Encoding encoding, const std::vector<Token> &tokens, const SpellScope &scope,
                 std::vector<SpellWord> *wordsOut, std::vector<GrammarIssue> *issuesOut);

std::vector<SpellWord> spellWords(QByteArrayView bytes, Encoding encoding, const std::vector<Token> &tokens, const SpellScope &scope)
{
    std::vector<SpellWord> words;
    analyzeLine(bytes, encoding, tokens, scope, &words, nullptr);
    return words;
}

std::vector<GrammarIssue> grammarIssues(QByteArrayView bytes, Encoding encoding, const std::vector<Token> &tokens, const SpellScope &scope)
{
    std::vector<GrammarIssue> issues;
    analyzeLine(bytes, encoding, tokens, scope, nullptr, &issues);
    return issues;
}

void analyzeLine(QByteArrayView bytes, Encoding encoding, const std::vector<Token> &tokens, const SpellScope &scope,
                 std::vector<SpellWord> *wordsOut, std::vector<GrammarIssue> *issuesOut)
{
    std::vector<qint32> offsets;
    const QString text = decodeToString(bytes.toByteArray(), encoding, &offsets);
    const qsizetype count = text.size();
    if (count == 0)
        return;
    // Byte offset -> the first character at or after it.
    const auto charAt = [&](qsizetype byte) {
        return qsizetype(std::lower_bound(offsets.begin(), offsets.end(), qint32(byte)) - offsets.begin());
    };

    // What each character is.
    std::vector<Segment> segment(size_t(count), scope.plainIsText ? Segment::Prose : Segment::None);
    for (const Token &token : tokens) {
        Segment kind = Segment::None;
        switch (token.kind) {
        case TokenKind::Plain:
        case TokenKind::Heading:
        case TokenKind::Quote:
        case TokenKind::Link:
            kind = scope.plainIsText ? Segment::Prose : Segment::None;
            break;
        case TokenKind::String:
            kind = scope.strings ? Segment::String : Segment::None;
            break;
        case TokenKind::Comment:
            kind = scope.comments && !scope.plainIsText ? Segment::Comment : Segment::None;
            break;
        case TokenKind::Variable: // "$name" inside a string: neither text nor the end of the string
            kind = Segment::Masked;
            break;
        default:
            break;
        }
        if (token.style & StyleCode)
            kind = Segment::None;
        const qsizetype from = charAt(token.start);
        const qsizetype to = std::min(count, charAt(token.start + token.length));
        for (qsizetype i = from; i < to; ++i)
            segment[size_t(i)] = kind;
    }

    // A working copy: masked characters, escapes and quotes become spaces (positions stay).
    QString work = text;
    for (qsizetype i = 0; i < count; ++i) {
        if (segment[size_t(i)] == Segment::Masked)
            work[i] = u' ';
    }

    std::vector<SpellWord> words;
    // Grammar runs on the original text, split where placeholders and escapes are.
    const auto grammarRun = [&](qsizetype from, qsizetype to, bool code) {
        if (!issuesOut)
            return;
        qsizetype start = from;
        for (qsizetype k = from; k <= to; ++k) {
            const bool cut = k == to || segment[size_t(k)] == Segment::Masked || (code && text[k] == u'\\');
            if (!cut)
                continue;
            if (k > start)
                grammarIn(text, start, k, offsets, *issuesOut);
            if (k < to && code && text[k] == u'\\')
                ++k; // the escaped character
            start = k + 1;
        }
    };
    std::function<void(qsizetype, qsizetype, bool)> addWords = [&](qsizetype from, qsizetype to, bool code) {
        for (qsizetype i = from; i < to;) {
            while (i < to && work[i].isSpace())
                ++i;
            qsizetype end = i;
            while (end < to && !work[end].isSpace())
                ++end;
            qsizetype a = i;
            qsizetype b = end;
            i = end;
            // A path or a file name is not a word; the text around it is checked (2026-11-15).
            if (looksLikePath(QStringView(work).mid(a, b - a)))
                continue;
            // An option ("/C", "-f", "--name") and the program of a command line before one
            // ("cmd /C ...", "php -f ...", "grep -r").
            if (isOption(QStringView(work).left(b), a))
                continue;
            qsizetype next = end;
            while (next < to && work[next].isSpace())
                ++next;
            if (next < to && isOption(QStringView(work).left(to), next))
                continue;
            // Escapes ("eins\nZeile", "\"zitiert\""): spaces, then the parts are words.
            if (code && QStringView(work).mid(a, b - a).contains(u'\\')) {
                for (qsizetype k = a; k < b; ++k) {
                    if (work[k] == u'\\') {
                        const qsizetype escape = std::max<qsizetype>(2, escapeLength(QStringView(work).left(b), k));
                        for (qsizetype e = k; e < std::min(b, k + escape); ++e)
                            work[e] = u' ';
                        k += escape - 1;
                    }
                }
                addWords(a, b, false);
                continue;
            }
            while (a < b && isEdgePunctuation(work[a]))
                ++a;
            while (b > a && isEdgePunctuation(work[b - 1]))
                --b;
            if (b - a < 2)
                continue;
            const QStringView chunk = QStringView(work).mid(a, b - a);
            if (looksLikeCode(chunk, scope.skipCapitals) || std::any_of(chunk.begin(), chunk.end(), isCjk))
                continue;
            // Prose: a few marks that are not code there ("and/or" is two words).
            Q_UNUSED(code);
            if (!std::all_of(chunk.begin(), chunk.end(), [](QChar c) {
                    return c.isLetter() || c.isMark() || isApostrophe(c) || c == u'-' || c == QChar(0x00AD);
                }))
                continue;
            words.push_back({offsets[size_t(a)], offsets[size_t(b)] - offsets[size_t(a)], chunk.toString()});
        }
    };

    for (qsizetype i = 0; i < count;) {
        const Segment kind = segment[size_t(i)];
        if (kind == Segment::None) {
            ++i;
            continue;
        }
        // A string runs over its placeholders ("Hallo $name. Text" is one string).
        qsizetype end = i + 1;
        const auto sameRun = [&](Segment next) {
            if (kind == Segment::String || kind == Segment::Masked)
                return next == Segment::String || next == Segment::Masked;
            return next == kind;
        };
        while (end < count && sameRun(segment[size_t(end)]))
            ++end;
        if (kind == Segment::String || kind == Segment::Masked) {
            qsizetype a = i;
            qsizetype b = end;
            // The quotes, also """...""" and r"...", @"..."; an escaped quote (\") is not the end.
            // Escapes are resolved per word later, after paths are recognized ("C:\new\data").
            while (a < b && (isQuote(work[a]) || ((work[a] == u'@' || work[a].isLetter()) && a + 1 < b && isQuote(work[a + 1]) && a == i)))
                ++a;
            while (b > a && isQuote(work[b - 1]) && !(b - 2 >= a && work[b - 2] == u'\\'))
                --b;
            const QStringView content = QStringView(work).mid(a, b - a).trimmed();
            // A string without spaces is text only as one word with a capital ("Title"); in
            // small letters it is usually a key, an event or a type ("click", "utf8").
            bool isText = content.contains(u' ');
            if (!isText && content.size() >= 2) {
                const bool capitalized = content.front().isUpper()
                                         && std::all_of(content.begin() + 1, content.end(), [](QChar c) { return c.isLower() || isApostrophe(c); });
                isText = capitalized;
            }
            if (isText) {
                grammarRun(a, b, true);
                if (wordsOut)
                    addWords(a, b, true);
            }
        } else {
            grammarRun(i, end, kind == Segment::Comment);
            if (wordsOut)
                addWords(i, end, kind == Segment::Comment);
        }
        i = end;
    }
    if (wordsOut)
        *wordsOut = std::move(words);
}

} // namespace wplus
