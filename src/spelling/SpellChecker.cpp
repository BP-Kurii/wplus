#include "SpellChecker.h"

#include "SpellDictionary.h"

#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QThreadPool>

namespace wplus {

struct SpellChecker::Shared
{
    mutable QMutex mutex;
    std::vector<Language> languages;
    std::vector<std::shared_ptr<const SpellDictionary>> dictionaries;
    bool loaded = false;
    quint64 generation = 0; // raised by every change of the languages or words
    QHash<QString, bool> results;
    QSet<QString> pending;
    QSet<QString> userWords;
    QSet<QString> ignored;
    bool running = false;
    SpellChecker *owner = nullptr; // cleared when the checker goes away
    // Checked selections in one language: every installed language, loaded on demand.
    std::vector<Language> available;
    QHash<QString, std::shared_ptr<const SpellDictionary>> single; // by language
    QSet<QString> failed;                                          // could not be loaded
    QHash<QString, bool> singleResults;                            // "<language>\n<word>"
    QSet<QString> singlePending;

    // Right in any language, or a user word; "E-Mail-Adresse" also if every part is right.
    static bool check(const QString &word, const std::vector<std::shared_ptr<const SpellDictionary>> &dictionaries)
    {
        const auto right = [&](QStringView w) {
            return std::any_of(dictionaries.begin(), dictionaries.end(), [w](const auto &d) { return d->check(w); });
        };
        if (right(word))
            return true;
        // A typographic apostrophe: "don’t" is "don't".
        if (word.contains(QChar(0x2019))) {
            QString straight = word;
            straight.replace(QChar(0x2019), QLatin1Char('\''));
            if (right(straight))
                return true;
        }
        if (word.contains(QLatin1Char('-'))) {
            const QStringList parts = word.split(QLatin1Char('-'), Qt::SkipEmptyParts);
            return !parts.isEmpty() && std::all_of(parts.begin(), parts.end(), [&](const QString &part) {
                return part.size() < 2 || right(part);
            });
        }
        return false;
    }
};

SpellChecker::SpellChecker(QObject *parent)
    : SpellService(parent)
    , m_shared(std::make_shared<Shared>())
{
    m_shared->owner = this;
}

SpellChecker::~SpellChecker()
{
    QMutexLocker lock(&m_shared->mutex);
    m_shared->owner = nullptr;
    m_shared->pending.clear();
}

void SpellChecker::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    emit checked();
}

void SpellChecker::setLanguages(const std::vector<Language> &languages)
{
    {
        QMutexLocker lock(&m_shared->mutex);
        const auto same = [](const Language &a, const Language &b) { return a.id == b.id && a.aff == b.aff && a.dic == b.dic; };
        if (std::equal(languages.begin(), languages.end(), m_shared->languages.begin(), m_shared->languages.end(), same))
            return;
        m_shared->languages = languages;
        m_shared->dictionaries.clear();
        m_shared->loaded = false;
        m_shared->results.clear();
        m_shared->pending.clear();
        ++m_shared->generation;
    }
    emit checked();
}

QStringList SpellChecker::languages() const
{
    QMutexLocker lock(&m_shared->mutex);
    QStringList ids;
    for (const Language &language : m_shared->languages)
        ids << language.id;
    return ids;
}

void SpellChecker::setOptions(bool strings, bool comments, bool skipCapitals)
{
    if (m_strings == strings && m_comments == comments && m_skipCapitals == skipCapitals)
        return;
    m_strings = strings;
    m_comments = comments;
    m_skipCapitals = skipCapitals;
    emit checked();
}

std::vector<SpellWord> SpellChecker::words(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                           const QString &formatId) const
{
    return spellWords(line, encoding, tokens, scopeFor(formatId));
}

void SpellChecker::setGrammarEnabled(bool enabled)
{
    if (m_grammar == enabled)
        return;
    m_grammar = enabled;
    emit checked();
}

std::vector<GrammarIssue> SpellChecker::grammar(QByteArrayView line, Encoding encoding, const std::vector<Token> &tokens,
                                                const QString &formatId) const
{
    if (!m_grammar)
        return {};
    return grammarIssues(line, encoding, tokens, scopeFor(formatId));
}

SpellScope SpellChecker::scopeFor(const QString &formatId) const
{
    SpellScope scope = spellScopeFor(formatId);
    scope.strings = m_strings;
    scope.comments = m_comments;
    scope.skipCapitals = m_skipCapitals;
    return scope;
}

SpellChecker::State SpellChecker::state(const QString &word)
{
    if (!m_enabled)
        return State::Right;
    QMutexLocker lock(&m_shared->mutex);
    if (m_shared->languages.empty() || m_shared->userWords.contains(word) || m_shared->ignored.contains(word))
        return State::Right;
    if (const auto it = m_shared->results.constFind(word); it != m_shared->results.constEnd())
        return it.value() ? State::Right : State::Wrong;
    m_shared->pending.insert(word);
    lock.unlock();
    schedule();
    return State::Unknown;
}

void SpellChecker::schedule()
{
    {
        QMutexLocker lock(&m_shared->mutex);
        if (m_shared->running || (m_shared->pending.isEmpty() && m_shared->singlePending.isEmpty()))
            return;
        m_shared->running = true;
    }
    startWorker();
}

void SpellChecker::startWorker()
{
    // One job at a time; it runs until the queue is empty and holds the shared state, so it
    // can finish safely after the checker is gone.
    QThreadPool::globalInstance()->start([shared = m_shared] {
        while (true) {
            std::vector<Language> load;
            quint64 generation = 0;
            {
                QMutexLocker lock(&shared->mutex);
                if (!shared->loaded) {
                    load = shared->languages;
                    generation = shared->generation;
                }
            }
            if (!load.empty()) { // outside the lock: loading takes up to a few hundred milliseconds
                std::vector<std::shared_ptr<const SpellDictionary>> dictionaries;
                for (const Language &language : load) {
                    if (auto dictionary = SpellDictionary::load(language.aff, language.dic))
                        dictionaries.push_back(std::move(dictionary));
                }
                QMutexLocker lock(&shared->mutex);
                if (generation == shared->generation) {
                    shared->dictionaries = std::move(dictionaries);
                    shared->loaded = true;
                }
                continue;
            }
            QStringList batch;
            std::vector<std::shared_ptr<const SpellDictionary>> dictionaries;
            {
                QMutexLocker lock(&shared->mutex);
                generation = shared->generation;
                for (auto it = shared->pending.begin(); it != shared->pending.end() && batch.size() < 200;) {
                    batch << *it;
                    it = shared->pending.erase(it);
                }
                if (batch.isEmpty() && !shared->singlePending.isEmpty()) {
                    // A checked selection: one word in one language (load its dictionary first).
                    const QString key = *shared->singlePending.begin();
                    shared->singlePending.erase(shared->singlePending.begin());
                    const QString language = key.section(QLatin1Char('\n'), 0, 0);
                    const QString word = key.section(QLatin1Char('\n'), 1);
                    std::shared_ptr<const SpellDictionary> dictionary = shared->single.value(language);
                    Language files;
                    for (const Language &candidate : shared->available) {
                        if (candidate.id == language)
                            files = candidate;
                    }
                    lock.unlock();
                    if (!dictionary && !files.aff.isEmpty()) {
                        std::shared_ptr<const SpellDictionary> loaded = SpellDictionary::load(files.aff, files.dic);
                        QMutexLocker relock(&shared->mutex);
                        if (loaded)
                            shared->single.insert(language, loaded);
                        else
                            shared->failed.insert(language);
                        dictionary = loaded;
                    }
                    const bool right = !dictionary || Shared::check(word, {dictionary});
                    QMutexLocker relock(&shared->mutex);
                    shared->singleResults.insert(key, right);
                    if (shared->owner)
                        QMetaObject::invokeMethod(shared->owner, "notifyChecked", Qt::QueuedConnection);
                    continue;
                }
                if (batch.isEmpty()) {
                    shared->running = false;
                    return;
                }
                dictionaries = shared->dictionaries;
            }
            QHash<QString, bool> found;
            for (const QString &word : batch)
                found.insert(word, dictionaries.empty() || Shared::check(word, dictionaries));
            QMutexLocker lock(&shared->mutex);
            if (generation != shared->generation)
                continue;
            for (auto it = found.cbegin(); it != found.cend(); ++it)
                shared->results.insert(it.key(), it.value());
            if (shared->owner) // queued: the checker lives on the GUI thread
                QMetaObject::invokeMethod(shared->owner, "notifyChecked", Qt::QueuedConnection);
        }
    });
}

void SpellChecker::setAvailableLanguages(const std::vector<SpellLanguage> &languages)
{
    QMutexLocker lock(&m_shared->mutex);
    m_shared->available = languages;
    m_shared->failed.clear();
}

SpellChecker::State SpellChecker::stateIn(const QString &word, const QString &language)
{
    QMutexLocker lock(&m_shared->mutex);
    if (m_shared->userWords.contains(word) || m_shared->ignored.contains(word) || m_shared->failed.contains(language))
        return State::Right;
    const QString key = language + QLatin1Char('\n') + word;
    if (const auto it = m_shared->singleResults.constFind(key); it != m_shared->singleResults.constEnd())
        return it.value() ? State::Right : State::Wrong;
    m_shared->singlePending.insert(key);
    lock.unlock();
    schedule();
    return State::Unknown;
}

QStringList SpellChecker::suggestIn(const QString &word, const QString &language, int max) const
{
    std::shared_ptr<const SpellDictionary> dictionary;
    {
        QMutexLocker lock(&m_shared->mutex);
        dictionary = m_shared->single.value(language);
    }
    return dictionary ? dictionary->suggest(word, max, 300) : QStringList();
}

void SpellChecker::notifyChecked()
{
    emit checked();
}

QStringList SpellChecker::suggest(const QString &word, int max) const
{
    std::vector<std::shared_ptr<const SpellDictionary>> dictionaries;
    {
        QMutexLocker lock(&m_shared->mutex);
        dictionaries = m_shared->dictionaries;
    }
    QStringList result;
    for (const auto &dictionary : dictionaries) {
        for (const QString &suggestion : dictionary->suggest(word, max, 300)) {
            if (!result.contains(suggestion) && result.size() < max)
                result << suggestion;
        }
    }
    return result;
}

void SpellChecker::setUserWords(const QStringList &words)
{
    {
        QMutexLocker lock(&m_shared->mutex);
        const QSet<QString> set(words.begin(), words.end());
        if (set == m_shared->userWords)
            return;
        m_shared->userWords = set;
    }
    emit checked();
}

void SpellChecker::addUserWord(const QString &word)
{
    {
        QMutexLocker lock(&m_shared->mutex);
        m_shared->userWords.insert(word);
    }
    emit checked();
}

void SpellChecker::ignore(const QString &word)
{
    {
        QMutexLocker lock(&m_shared->mutex);
        m_shared->ignored.insert(word);
    }
    emit checked();
}

QStringList SpellChecker::userWords() const
{
    QMutexLocker lock(&m_shared->mutex);
    QStringList words(m_shared->userWords.begin(), m_shared->userWords.end());
    words.sort(Qt::CaseInsensitive);
    return words;
}

bool SpellChecker::isIdle() const
{
    QMutexLocker lock(&m_shared->mutex);
    return !m_shared->running && m_shared->pending.isEmpty() && m_shared->singlePending.isEmpty();
}

} // namespace wplus

wplus::SpellService *wplus_create_spell_service(QObject *parent)
{
    return new wplus::SpellChecker(parent);
}
