#pragma once

#include "spelling/wplus_spelling_export.h"

#include "SpellText.h"
#include "editor/SpellService.h"

#include <memory>
#include <vector>

namespace wplus {

// Spell checking for the editors of a window. Words are checked on a worker thread
// and remembered: a view asks for the state of the words it shows, gets Unknown for new ones
// (they are queued) and repaints on checked(). Dictionaries are loaded by the worker when they
// are first needed. A word is right if any of the languages knows it (e.g. German and English
// in one document).
class WPLUS_SPELLING_EXPORT SpellChecker : public SpellService
{
    Q_OBJECT

public:
    using Language = SpellLanguage;

    explicit SpellChecker(QObject *parent = nullptr);
    ~SpellChecker() override;

    bool isEnabled() const override { return m_enabled; }
    void setEnabled(bool enabled) override;
    void setLanguages(const std::vector<SpellLanguage> &languages) override;
    QStringList languages() const override;
    void setOptions(bool strings, bool comments, bool skipCapitals) override;
    SpellScope scopeFor(const QString &formatId) const;

    std::vector<SpellWord> words(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                 const QString &formatId) const override;
    State state(const QString &word) override;
    QStringList suggest(const QString &word, int max = 8) const override;
    void setAvailableLanguages(const std::vector<SpellLanguage> &languages) override;
    State stateIn(const QString &word, const QString &language) override;
    QStringList suggestIn(const QString &word, const QString &language, int max = 8) const override;

    void setGrammarEnabled(bool enabled) override;
    bool isGrammarEnabled() const override { return m_grammar; }
    std::vector<GrammarIssue> grammar(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                      const QString &formatId) const override;

    void setUserWords(const QStringList &words) override;
    void addUserWord(const QString &word) override;
    void ignore(const QString &word) override;
    QStringList userWords() const override;
    bool isIdle() const override;

private:
    struct Shared;
    void schedule();
    void startWorker();
    Q_INVOKABLE void notifyChecked();

    std::shared_ptr<Shared> m_shared;
    bool m_enabled = true;
    bool m_strings = true;
    bool m_comments = true;
    bool m_skipCapitals = true;
    bool m_grammar = true;
};

} // namespace wplus

// For the window, which loads this library at run time (QLibrary): a new checker.
extern "C" WPLUS_SPELLING_EXPORT wplus::SpellService *wplus_create_spell_service(QObject *parent);
