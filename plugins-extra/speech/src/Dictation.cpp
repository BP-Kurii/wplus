#include "Dictation.h"

#include <QRegularExpression>

#include <algorithm>

namespace speech {

QString Dictation::simplified(const QString &text)
{
    QString out;
    out.reserve(text.size());
    bool space = false;
    for (const QChar c : text) {
        if (c.isLetterOrNumber()) {
            if (space && !out.isEmpty())
                out += QLatin1Char(' ');
            out += c.toLower();
            space = false;
        } else {
            space = true;
        }
    }
    return out;
}

const QStringList &Dictation::stopPhrases()
{
    static const QStringList phrases{
        QStringLiteral("beende transkript"),  QStringLiteral("beende das transkript"), QStringLiteral("transkript beenden"),
        QStringLiteral("beende transcript"),  QStringLiteral("ende transkript"),       QStringLiteral("beende diktat"),
        QStringLiteral("diktat beenden"),     QStringLiteral("end transcript"),        QStringLiteral("end the transcript"),
        QStringLiteral("stop transcript"),    QStringLiteral("stop dictation"),        QStringLiteral("end dictation"),
    };
    return phrases;
}

bool Dictation::isHallucination(const QString &text)
{
    static const QStringList known{
        QStringLiteral("untertitel im auftrag des zdf"), QStringLiteral("untertitelung des zdf"),
        QStringLiteral("untertitel der amara org community"), QStringLiteral("vielen dank fürs zuschauen"),
        QStringLiteral("vielen dank für ihre aufmerksamkeit"), QStringLiteral("thank you for watching"),
        QStringLiteral("thanks for watching"), QStringLiteral("musik"), QStringLiteral("music"),
        QStringLiteral("applaus"), QStringLiteral("untertitel von stephanie geiges"),
    };
    const QString s = simplified(text);
    if (s.isEmpty())
        return true;
    for (const QString &k : known) {
        // The phrase, maybe with a year or a name after it ("Untertitelung des ZDF, 2020").
        if (s == k || (s.startsWith(k + QLatin1Char(' ')) && s.size() <= k.size() + 24))
            return true;
    }
    return false;
}

QString Dictation::withoutStopPhrase(const QString &recognized, bool *stop)
{
    QString text = recognized.trimmed();
    *stop = false;
    // A stop phrase at the end of the utterance: the words before it are still written.
    const QString plain = simplified(text);
    for (const QString &phrase : stopPhrases()) {
        if (plain == phrase || plain.endsWith(QLatin1Char(' ') + phrase)) {
            *stop = true;
            // Cut the phrase off the original text: count its words from the end.
            const int words = int(phrase.count(QLatin1Char(' '))) + 1;
            static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]+"));
            QList<qsizetype> starts;
            for (auto it = word.globalMatch(text); it.hasNext();)
                starts << it.next().capturedStart();
            text = starts.size() > words ? text.left(starts[starts.size() - words]) : QString();
            // Punctuation left before the phrase ("Das war's. Beende Transkript.") stays.
            text = text.trimmed();
            if (text.endsWith(QLatin1Char(',')))
                text.chop(1);
            break;
        }
    }
    return text;
}

DictationStep Dictation::process(const QString &recognized, QChar before)
{
    DictationStep step;
    if (isHallucination(recognized))
        return step;
    const QString text = withoutStopPhrase(recognized, &step.stop);
    if (text.isEmpty())
        return step;
    // A space between this and the text before, unless at a line start or after a space.
    const bool needsSpace = !before.isNull() && !before.isSpace() && before != QLatin1Char('(') && before != QLatin1Char('"')
                            && before != QChar(0x201E) && before != QChar(0x201C);
    step.insert = (needsSpace ? QStringLiteral(" ") : QString()) + text;
    return step;
}

namespace {

bool isOneOf(const QString &plain, std::initializer_list<const char *> phrases)
{
    for (const char *phrase : phrases)
        if (plain == QString::fromUtf8(phrase))
            return true;
    return false;
}

QString currentLine(const QString &before)
{
    return before.mid(before.lastIndexOf(QLatin1Char('\n')) + 1);
}

// The start of a line's text after a list or quote mark ("- ", "> ", "1. "): its length.
qsizetype markLength(const QString &line)
{
    static const QRegularExpression mark(QStringLiteral("^\\s*(?:>\\s?)*(?:[-*+]\\s+|\\d+[.)]\\s+)?"));
    return mark.match(line).capturedLength();
}

bool isListItem(const QString &line)
{
    static const QRegularExpression item(QStringLiteral("^\\s*(?:>\\s?)*(?:[-*+]|\\d+[.)])\\s"));
    return item.match(line).hasMatch();
}

bool endsWithBlank(const QString &line)
{
    return line.isEmpty() || line.back().isSpace();
}

} // namespace

QStringList Dictation::sentences(const QString &text)
{
    QStringList out;
    static const QRegularExpression end(QStringLiteral("(?<=[.!?])\\s+"));
    for (const QString &part : text.trimmed().split(end, Qt::SkipEmptyParts))
        out << part.trimmed();
    return out;
}

DictationCommand Dictation::command(const QString &sentence)
{
    const QString plain = simplified(sentence);
    if (isOneOf(plain, {"neue zeile", "neue zeilen", "zeilenumbruch", "zeilen umbruch", "zeilen und bruch", "nächste zeile",
                        "new line", "newline", "next line", "line break"}))
        return DictationCommand::NewLine;
    if (isOneOf(plain, {"neuer absatz", "neue absatz", "neuen absatz", "absatz", "nächster absatz", "new paragraph",
                        "paragraph", "next paragraph"}))
        return DictationCommand::Paragraph;
    if (isOneOf(plain, {"zitat ende", "zitat beenden", "ende zitat", "ende des zitats", "zitatende", "beende zitat",
                        "beende das zitat", "zitat aus", "end quote", "end of quote", "quote end", "unquote"}))
        return DictationCommand::QuoteEnd;
    if (isOneOf(plain, {"zitat", "zitat beginnen", "beginne zitat", "beginne ein zitat", "starte zitat", "zitat anfang",
                        "anfang zitat", "quote", "begin quote", "start quote", "open quote"}))
        return DictationCommand::QuoteStart;
    if (isOneOf(plain, {"auflistung ende", "auflistung beenden", "ende auflistung", "ende der auflistung", "beende auflistung",
                        "beende die auflistung", "aufzählung ende", "aufzählung beenden", "ende aufzählung", "ende der aufzählung",
                        "liste ende", "liste beenden", "ende liste", "end list", "end of list", "list end", "end bullets"}))
        return DictationCommand::ListEnd;
    if (isOneOf(plain, {"auflistung", "auflistung beginnen", "beginne auflistung", "beginne eine auflistung", "starte auflistung",
                        "aufzählung", "beginne aufzählung", "stichpunkte", "liste", "beginne liste", "list", "bullet list",
                        "start list", "begin list", "bullets", "bullet points"}))
        return DictationCommand::ListStart;
    return DictationCommand::None;
}

DictationEdit Dictation::removeLast(const QString &before, TextUnit unit)
{
    DictationEdit edit;
    const qsizetype size = before.size();
    const auto isWord = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-'); };
    switch (unit) {
    case TextUnit::Point: {
        qsizetype end = size;
        while (end > 0 && before[end - 1].isSpace())
            --end;
        return removeLast(before, isListItem(currentLine(before.left(end))) ? TextUnit::ListItem : TextUnit::Period);
    }
    case TextUnit::Word: {
        // The word, not the punctuation after it: "Heute ist schön." -> "Heute ist."
        qsizetype end = size;
        while (end > 0 && (before[end - 1].isSpace() || QStringLiteral(".,!?;:“\"").contains(before[end - 1])))
            --end;
        qsizetype start = end;
        while (start > 0 && isWord(before[start - 1]))
            --start;
        while (start > 0 && before[start - 1] == QLatin1Char(' '))
            --start;
        edit.remove = size - start;
        edit.insert = before.mid(end);
        return edit;
    }
    case TextUnit::Sentence: {
        qsizetype end = size;
        while (end > 0 && before[end - 1].isSpace())
            --end;
        qsizetype at = end;
        while (at > 0 && QStringLiteral(".!?“\"").contains(before[at - 1]))
            --at;
        qsizetype start = at;
        while (start > 0 && !QStringLiteral(".!?\n").contains(before[start - 1]))
            --start;
        // Not into a line's list or quote mark.
        const qsizetype lineStart = before.lastIndexOf(QLatin1Char('\n'), at > 0 ? at - 1 : 0) + 1;
        if (start <= lineStart)
            start = lineStart + markLength(before.mid(lineStart, at - lineStart));
        edit.remove = size - start;
        return edit;
    }
    case TextUnit::Line: {
        const qsizetype from = before.endsWith(QLatin1Char('\n')) ? size - 2 : size - 1;
        edit.remove = size - (before.lastIndexOf(QLatin1Char('\n'), std::max<qsizetype>(from, 0)) + 1);
        if (from < 0)
            edit.remove = size;
        return edit;
    }
    case TextUnit::Paragraph: {
        qsizetype end = size;
        while (end > 0 && before[end - 1].isSpace())
            --end;
        const qsizetype blank = before.lastIndexOf(QStringLiteral("\n\n"), std::max<qsizetype>(end - 1, 0));
        edit.remove = size - (blank < 0 || end == 0 ? 0 : blank + 2);
        return edit;
    }
    case TextUnit::ListItem: {
        // The last line that is a list item, with the line break before it.
        qsizetype lineEnd = size;
        while (lineEnd > 0) {
            const qsizetype lineStart = before.lastIndexOf(QLatin1Char('\n'), lineEnd - 1) + 1;
            const QString line = before.mid(lineStart, lineEnd - lineStart);
            if (isListItem(line)) {
                edit.remove = size - std::max<qsizetype>(lineStart - 1, 0);
                return edit;
            }
            if (!line.trimmed().isEmpty() || lineStart == 0)
                return edit; // text that is no list item: nothing
            lineEnd = lineStart - 1;
        }
        return edit;
    }
    case TextUnit::Period: {
        qsizetype end = size;
        while (end > 0 && before[end - 1].isSpace())
            --end;
        if (end > 0 && before[end - 1] == QLatin1Char('.')) {
            edit.remove = size - (end - 1);
            edit.insert = before.mid(end);
        }
        return edit;
    }
    }
    return edit;
}

QString DictationWriter::prefix() const
{
    QString p;
    if (m_quote && m_markdown)
        p = QStringLiteral("> ");
    if (m_list)
        p += QStringLiteral("- ");
    return p;
}

DictationEdit DictationWriter::write(const QString &text, const QString &before) const
{
    DictationEdit edit;
    if (m_list) {
        // One item per sentence; short notes without their period.
        QString written = before;
        for (QString item : Dictation::sentences(text)) {
            if (item.endsWith(QLatin1Char('.')) && !item.endsWith(QStringLiteral("..")))
                item.chop(1);
            item = item.trimmed();
            if (item.isEmpty())
                continue;
            item[0] = item[0].toUpper();
            const QString line = currentLine(written);
            QString piece;
            if (line == prefix() || (line.isEmpty() && prefix().isEmpty()))
                piece = item;
            else if (line.trimmed().isEmpty())
                piece = prefix() + item;
            else
                piece = m_newline + prefix() + item;
            edit.insert += piece;
            written += piece;
        }
        return edit;
    }
    const QString line = currentLine(before);
    if (m_quote && m_markdown && line.isEmpty())
        edit.insert = prefix();
    else if (!before.isEmpty() && !endsWithBlank(before) && !before.endsWith(QLatin1Char('(')) && !before.endsWith(m_open)
             && !before.endsWith(QLatin1Char('"')))
        edit.insert = QStringLiteral(" ");
    edit.insert += text.trimmed();
    return edit;
}

DictationEdit DictationWriter::command(DictationCommand command, const QString &before)
{
    DictationEdit edit;
    const QString line = currentLine(before);
    const bool lineEmpty = line.trimmed().isEmpty();
    switch (command) {
    case DictationCommand::None:
        break;
    case DictationCommand::NewLine:
    case DictationCommand::Paragraph:
        if (m_list) { // the next item
            if (line != prefix())
                edit.insert = m_newline + prefix();
        } else if (m_quote && m_markdown) {
            edit.insert = command == DictationCommand::Paragraph ? m_newline + QStringLiteral(">") + m_newline + prefix()
                                                                 : m_newline + prefix();
        } else {
            edit.insert = command == DictationCommand::Paragraph ? m_newline + m_newline : m_newline;
        }
        break;
    case DictationCommand::QuoteStart:
        if (m_quote)
            break;
        m_quote = true;
        if (m_markdown) {
            // A block of its own: after a blank line.
            if (!lineEmpty)
                edit.insert = m_newline + m_newline;
            else if (!before.isEmpty() && !before.endsWith(m_newline + m_newline) && !before.endsWith(QStringLiteral("\n\n")))
                edit.insert = m_newline;
            edit.remove = lineEmpty ? line.size() : 0;
            edit.insert += prefix();
        } else {
            edit.insert = (!before.isEmpty() && !endsWithBlank(before) ? QStringLiteral(" ") : QString()) + m_open;
        }
        break;
    case DictationCommand::QuoteEnd:
        if (!m_quote)
            break;
        if (m_markdown) {
            if (line == prefix()) // nothing said on this line: no empty "> "
                edit.remove = line.size();
            else
                edit.insert = m_newline;
            m_quote = false;
            edit.insert += m_newline;
        } else {
            qsizetype spaces = 0;
            while (spaces < before.size() && before[before.size() - 1 - spaces] == QLatin1Char(' '))
                ++spaces;
            edit.remove = spaces;
            edit.insert = m_close;
            m_quote = false;
        }
        break;
    case DictationCommand::ListStart:
        if (m_list)
            break;
        if (!lineEmpty)
            edit.insert = m_markdown && !m_quote ? m_newline + m_newline : m_newline;
        else
            edit.remove = line.size();
        m_list = true;
        edit.insert += prefix();
        break;
    case DictationCommand::ListEnd:
        if (!m_list)
            break;
        if (line == prefix()) { // the empty item that waited
            edit.remove = line.size();
            m_list = false;
            edit.insert = prefix(); // "> " when the quote goes on
        } else {
            m_list = false;
            edit.insert = m_newline + (m_markdown && !m_quote ? m_newline : QString()) + prefix();
        }
        break;
    }
    return edit;
}

} // namespace speech
