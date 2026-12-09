#pragma once

// Counts of a text (characters, words, lines, sentences, paragraphs), fed piece by piece, e.g.
// for a large file. Header-only and QtCore-only: shared by the Text Tools plugin (Tools >
// Statistics) and w+'s status bar (words and characters of the document). Plugins may use it.

#include <QChar>
#include <QStringView>

namespace wplus {

struct TextStatistics
{
    qint64 characters = 0; // without line endings; a surrogate pair is one
    qint64 nonBlank = 0;   // characters that are not white space
    qint64 words = 0;
    qint64 lines = 0;
    qint64 sentences = 0;
    qint64 paragraphs = 0; // blocks of lines separated by blank lines
    qint64 bytes = 0;
    void add(QStringView text);
    void finish();
    int readingMinutes() const { return int((words + 199) / 200); } // 200 words a minute

private:
    bool m_inWord = false;
    bool m_lineHasText = false;
    bool m_inParagraph = false;
    bool m_sentenceEnd = false; // after "word." waiting for a blank
    bool m_lastWasNewline = true;
    bool m_any = false;
};
inline TextStatistics countText(QStringView text, qint64 bytes);

inline void TextStatistics::add(QStringView text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        m_any = true;
        if (c == QLatin1Char('\n')) {
            ++lines;
            if (!m_lineHasText)
                m_inParagraph = false; // a blank line ends the paragraph
            m_lineHasText = false;
            m_inWord = false;
            if (m_sentenceEnd) {
                ++sentences;
                m_sentenceEnd = false;
            }
            m_lastWasNewline = true;
            continue;
        }
        m_lastWasNewline = false;
        if (c == QLatin1Char('\r'))
            continue;
        if (c.isLowSurrogate())
            continue; // counted with its high surrogate
        ++characters;
        const bool space = c.isSpace();
        if (!space) {
            ++nonBlank;
            if (!m_lineHasText && !m_inParagraph) {
                ++paragraphs;
                m_inParagraph = true;
            }
            m_lineHasText = true;
        }
        // A character above U+FFFF (two UTF-16 units): its category decides (an emoji is no word).
        const bool letter = c.isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate()
                                ? QChar::isLetterOrNumber(QChar::surrogateToUcs4(c, text[i + 1]))
                                : c.isLetterOrNumber();
        const bool wordChar = letter
                              || ((c == QLatin1Char('\'') || c == QChar(0x2019) || c == QLatin1Char('-')) && m_inWord
                                  && i + 1 < text.size() && text[i + 1].isLetterOrNumber());
        if (wordChar && !m_inWord)
            ++words;
        if (m_sentenceEnd && !(c == QLatin1Char('.') || c == QLatin1Char('!') || c == QLatin1Char('?') || c == QLatin1Char('"')
                               || c == QLatin1Char(')') || c == QChar(0x201C) || c == QChar(0x201D))) {
            if (space)
                ++sentences;
            m_sentenceEnd = false;
        }
        if ((c == QLatin1Char('.') || c == QLatin1Char('!') || c == QLatin1Char('?')) && (m_inWord || m_sentenceEnd))
            m_sentenceEnd = true;
        m_inWord = wordChar;
    }
}

inline void TextStatistics::finish()
{
    if (m_sentenceEnd)
        ++sentences;
    m_sentenceEnd = false;
    if (m_any && !m_lastWasNewline)
        ++lines; // the last line has no line break
    if (m_any && m_lastWasNewline)
        ++lines; // the empty line after the last line break
    if (!m_any)
        lines = 0;
}

inline TextStatistics countText(QStringView text, qint64 bytes)
{
    TextStatistics statistics;
    statistics.bytes = bytes;
    statistics.add(text);
    statistics.finish();
    return statistics;
}

} // namespace wplus
