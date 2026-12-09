#pragma once

#include "spelling/wplus_spelling_export.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wplus {

// A Hunspell dictionary (.aff + .dic), read without the Hunspell library (spec: an established
// free format without a new dependency). Supported: flags (single, long, num, UTF-8),
// prefixes and suffixes with conditions and cross products, two-level suffixes (continuation
// classes), circumfixes, NEEDAFFIX, FORBIDDENWORD, KEEPCASE, ONLYINCOMPOUND, compounds by flags
// (COMPOUNDFLAG/BEGIN/MIDDLE/END, PERMIT/FORBID, MIN, WORDMAX), ICONV, IGNORE, CHECKSHARPS, and
// suggestions from REP, MAP, KEY, TRY and simple edits. Not supported: COMPOUNDRULE, morphology.
// Thread-safe for check() and suggest() once loaded (they do not change it), except while
// addWord() runs.
class WPLUS_SPELLING_EXPORT SpellDictionary
{
public:
    // Reads both files (UTF-8 or the SET encoding). nullptr with `error` set if they cannot be read.
    static std::unique_ptr<SpellDictionary> load(const QString &affPath, const QString &dicPath, QString *error = nullptr);
    ~SpellDictionary();

    // A single word (no spaces), as typed: case variants are handled here.
    bool check(QStringView word) const;
    // Up to `max` corrections, best first; stops after `budgetMs` with what it has found
    // (the likeliest corrections are tried first).
    QStringList suggest(QStringView word, int max = 8, int budgetMs = 400) const;
    // A word of the user (e.g. from the personal dictionary): accepted as it is and in other cases.
    void addWord(const QString &word);

    qsizetype wordCount() const { return m_words.size(); }

private:
    using Flag = char16_t;
    using Flags = std::u16string; // sorted

    struct Condition
    {
        struct Part
        {
            QString chars; // the characters of a [...] class, or one literal character
            bool negate = false;
            bool any = false; // "."
        };
        std::vector<Part> parts;
        bool matchesEnd(QStringView word) const;
        bool matchesStart(QStringView word) const;
    };
    struct Affix
    {
        Flag flag = 0;
        bool cross = false;
        QString strip;
        QString add;
        Flags continuation;
        Condition condition;
    };
    // One way a word is built: its root's flags and what the affixes add.
    struct Analysis
    {
        const Flags *root = nullptr;
        Flags continuation;   // the continuation classes of the affixes used
        int prefixes = 0;
        int suffixes = 0;
        bool affixesPermitCompound = true; // all affixes allow being inside a compound
        bool affixForbidsCompound = false;
    };
    enum class Part : quint8 { Single, First, Middle, Last };

    SpellDictionary() = default;
    bool parseAff(const QString &text, QString *error);
    bool parseDic(const QString &text, QString *error);
    Flags parseFlags(QStringView text) const;
    Flag parseFlag(QStringView text) const;
    static bool has(const Flags &flags, Flag flag) { return flag && std::binary_search(flags.begin(), flags.end(), flag); }

    const std::vector<Flags> *lookup(QStringView word) const;
    // Calls `found` for every analysis of `word` (roots, affixed forms); stops when it returns true.
    bool analyze(QStringView word, const std::function<bool(const Analysis &)> &found) const;
    bool valid(const Analysis &analysis, Part part) const;
    bool checkPart(QStringView word, Part part) const;
    bool checkCompound(QStringView word, int words) const;
    bool checkCase(QStringView word) const; // the exact word, or a compound
    QString convertInput(QStringView word) const;

    QHash<QString, std::vector<Flags>> m_words;
    std::vector<Affix> m_prefixes;
    std::vector<Affix> m_suffixes;
    QHash<QChar, std::vector<int>> m_prefixByFirst; // the first character of `add`
    QHash<QChar, std::vector<int>> m_suffixByLast;  // the last character of `add`
    std::vector<int> m_emptyPrefixes;
    std::vector<int> m_emptySuffixes;

    enum class FlagType : quint8 { Single, Long, Number, Utf8 } m_flagType = FlagType::Single;
    Flag m_needAffix = 0;
    Flag m_forbidden = 0;
    Flag m_keepCase = 0;
    Flag m_onlyInCompound = 0;
    Flag m_circumfix = 0;
    Flag m_compound = 0;
    Flag m_compoundBegin = 0;
    Flag m_compoundMiddle = 0;
    Flag m_compoundEnd = 0;
    Flag m_compoundPermit = 0;
    Flag m_compoundForbid = 0;
    Flag m_noSuggest = 0;
    int m_compoundMin = 3;
    int m_compoundWordMax = 0; // 0: no limit
    bool m_checkSharps = false;
    bool m_fullStrip = false;
    QString m_ignore;
    std::vector<std::pair<QString, QString>> m_iconv;
    std::vector<std::pair<QString, QString>> m_rep;
    std::vector<QStringList> m_map;
    QStringList m_keys;
    QString m_try;
};

} // namespace wplus
