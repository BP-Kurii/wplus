#pragma once

#include <QString>
#include <QStringList>

namespace speech {

// What happens with a recognized utterance in dictation: the text to insert (with the space
// before it) and whether the user ended the dictation ("Beende Transkript", "End Transcript").
// Pure functions, tested without a microphone.
struct DictationStep
{
    QString insert; // empty: nothing to insert
    bool stop = false;
};

// A sentence of a dictation that is a command, not text ("Neue Zeile", "Zitat", "Auflistung").
enum class DictationCommand { None, NewLine, Paragraph, QuoteStart, QuoteEnd, ListStart, ListEnd };

// What "Lösche den letzten Satz" (and the others) remove before the caret.
enum class TextUnit { Word, Sentence, Line, Paragraph, ListItem, Period, Point };

// A change at the caret: `remove` characters before it, then `insert`.
struct DictationEdit
{
    qsizetype remove = 0;
    QString insert;
    bool isEmpty() const { return remove == 0 && insert.isEmpty(); }
};

class Dictation
{
public:
    // The utterance without a stop phrase at its end; `stop` tells whether there was one.
    static QString withoutStopPhrase(const QString &recognized, bool *stop);
    // The sentences of an utterance, each with its punctuation ("Gut. Neue Zeile." -> 2).
    static QStringList sentences(const QString &text);
    // A sentence that is only a command: "Neue Zeile", "Zeilenumbruch", "Neuer Absatz",
    // "Zitat", "Zitat Ende", "Auflistung", "Auflistung beenden" (and English).
    static DictationCommand command(const QString &sentence);
    // What removing the last `unit` before the caret means for `before` (the text before it).
    // Point: the last list item when the last line is one, else the period at the end.
    static DictationEdit removeLast(const QString &before, TextUnit unit);
    // `before` is the character before the caret (0: start of the document).
    static DictationStep process(const QString &recognized, QChar before);

    // The phrases that end a dictation, in any case and with or without punctuation.
    static const QStringList &stopPhrases();
    // Whisper sometimes "hears" these in quiet or noise (from subtitles it was trained on):
    // an utterance that is only one of them is dropped.
    static bool isHallucination(const QString &text);
    // Lower case, letters and digits only, single spaces: for comparing spoken phrases.
    static QString simplified(const QString &text);
};

// Writes dictated text and the dictation's commands at the caret: a quote ("> " in Markdown,
// quotation marks elsewhere) and a list ("- ", one item per sentence) last until their end.
class DictationWriter
{
public:
    void setMarkdown(bool markdown) { m_markdown = markdown; }
    void setNewline(const QString &newline) { m_newline = newline; }
    void setQuotationMarks(const QString &open, const QString &close)
    {
        m_open = open;
        m_close = close;
    }
    bool inQuote() const { return m_quote; }
    bool inList() const { return m_list; }
    void reset()
    {
        m_quote = false;
        m_list = false;
    }
    // Dictated text (one or more sentences) after `before`, the text before the caret.
    DictationEdit write(const QString &text, const QString &before) const;
    DictationEdit command(DictationCommand command, const QString &before);

private:
    QString prefix() const; // of a new line: "> ", "- ", "> - " or nothing

    bool m_markdown = false;
    QString m_newline = QStringLiteral("\n");
    QString m_open = QString(QChar(0x201E));
    QString m_close = QString(QChar(0x201C));
    bool m_quote = false;
    bool m_list = false;
};

} // namespace speech
