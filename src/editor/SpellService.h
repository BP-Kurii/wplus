#pragma once

#include "editor/wplus_editor_export.h"

#include "core/Encoding.h"

#include <wplus/PluginApi.h>

#include <QObject>
#include <QString>
#include <QStringList>

#include <vector>

namespace wplus {

// A word of a line that spell checking looks at.
struct SpellWord
{
    qsizetype start = 0;  // byte offset in the line
    qsizetype length = 0; // bytes
    QString text;
    QString language;     // a checked selection's language (empty: the chosen languages)
};

// A grammar mistake in a line: what is wrong and how to correct it.
struct GrammarIssue
{
    qsizetype start = 0;  // byte offset in the line
    qsizetype length = 0; // bytes it replaces (0: something is missing at start)
    QString message;      // "Repeated word"
    QString replacement;  // the correction for [start, start + length)
    QString fix;          // the menu entry that applies it ("Remove the second word")
};

// A language to check with: its id ("de", "en-GB") and dictionary files.
struct SpellLanguage
{
    QString id;
    QString aff;
    QString dic;
};

// Spell checking as the editor and the window see it. It is implemented in
// wplus_spelling, a library of its own that the window loads after the start; the editor works
// without it (no marks). Results come asynchronously: state() answers Unknown for a word not
// checked yet and checked() follows when it is.
class WPLUS_EDITOR_EXPORT SpellService : public QObject
{
    Q_OBJECT

public:
    enum class State : quint8 { Unknown, Right, Wrong };

    using QObject::QObject;
    ~SpellService() override;

    virtual bool isEnabled() const = 0;
    virtual void setEnabled(bool enabled) = 0;
    // An empty list switches checking off. Forgets all results.
    virtual void setLanguages(const std::vector<SpellLanguage> &languages) = 0;
    virtual QStringList languages() const = 0;
    // What is checked in code (strings, comments) and whether words in capitals are skipped.
    virtual void setOptions(bool strings, bool comments, bool skipCapitals) = 0;

    // The words of a line that are checked, from its highlighting tokens and its format.
    virtual std::vector<SpellWord> words(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                         const QString &formatId) const = 0;
    // Thread-safe. Unknown: not checked yet (queued).
    virtual State state(const QString &word) = 0;
    // Corrections, best first; quick (time-limited).
    virtual QStringList suggest(const QString &word, int max = 8) const = 0;

    // A selection checked in one language (Check Spelling In): all installed languages, of which
    // a dictionary is loaded when it is first asked for.
    virtual void setAvailableLanguages(const std::vector<SpellLanguage> &languages) = 0;
    virtual State stateIn(const QString &word, const QString &language) = 0;
    virtual QStringList suggestIn(const QString &word, const QString &language, int max = 8) const = 0;

    // Grammar (simple rules: repeated words, spaces around punctuation, capitals after a
    // sentence), on the same text as spelling; quick, on the calling thread.
    virtual void setGrammarEnabled(bool enabled) = 0;
    virtual bool isGrammarEnabled() const = 0;
    virtual std::vector<GrammarIssue> grammar(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                              const QString &formatId) const = 0;

    virtual void setUserWords(const QStringList &words) = 0;
    virtual void addUserWord(const QString &word) = 0;
    virtual void ignore(const QString &word) = 0; // until the window closes
    virtual QStringList userWords() const = 0;
    // True when no words are waiting (tests).
    virtual bool isIdle() const = 0;

signals:
    void checked(); // new results or settings: views repaint
};

} // namespace wplus
