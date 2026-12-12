#include "SpellDictionary.h"

#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <functional>

namespace wplus {

namespace {

QString readText(const QString &path, const QByteArray &encoding, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return {};
    }
    QByteArray bytes = file.readAll();
    if (bytes.startsWith("\xEF\xBB\xBF"))
        bytes.remove(0, 3);
    QStringDecoder decoder(encoding.isEmpty() ? QByteArray("UTF-8") : encoding);
    if (!decoder.isValid())
        decoder = QStringDecoder(QStringDecoder::Utf8);
    return decoder(bytes);
}

// The encoding named by "SET" in the first lines of an .aff file (default UTF-8).
QByteArray affEncoding(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (int i = 0; i < 200 && !file.atEnd(); ++i) {
        const QByteArray line = file.readLine().trimmed();
        if (line.startsWith("SET "))
            return line.mid(4).trimmed();
    }
    return {};
}

QStringList fields(QStringView line)
{
    QStringList result;
    for (const QStringView part : line.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        for (const QStringView piece : part.split(QLatin1Char('\t'), Qt::SkipEmptyParts))
            result << piece.toString();
    }
    return result;
}

// While suggest() runs, the parts of compounds it has checked: the candidates share most
// of them ("Fehler" + ...). One per thread, so suggest() stays thread-safe.
thread_local QHash<QString, bool> *t_partCache = nullptr;

bool isAllUpper(QStringView word)
{
    bool letter = false;
    for (const QChar c : word) {
        if (c.isLower())
            return false;
        letter = letter || c.isLetter();
    }
    return letter;
}

} // namespace

// ---------------------------------------------------------------- conditions

bool SpellDictionary::Condition::matchesEnd(QStringView word) const
{
    if (qsizetype(parts.size()) > word.size())
        return false;
    const qsizetype start = word.size() - qsizetype(parts.size());
    for (size_t i = 0; i < parts.size(); ++i) {
        const Part &part = parts[i];
        if (part.any)
            continue;
        const bool in = part.chars.contains(word[start + qsizetype(i)]);
        if (in == part.negate)
            return false;
    }
    return true;
}

bool SpellDictionary::Condition::matchesStart(QStringView word) const
{
    if (qsizetype(parts.size()) > word.size())
        return false;
    for (size_t i = 0; i < parts.size(); ++i) {
        const Part &part = parts[i];
        if (part.any)
            continue;
        const bool in = part.chars.contains(word[qsizetype(i)]);
        if (in == part.negate)
            return false;
    }
    return true;
}

// ---------------------------------------------------------------- loading

SpellDictionary::~SpellDictionary() = default;

std::unique_ptr<SpellDictionary> SpellDictionary::load(const QString &affPath, const QString &dicPath, QString *error)
{
    std::unique_ptr<SpellDictionary> dictionary(new SpellDictionary);
    const QByteArray encoding = affEncoding(affPath);
    const QString aff = readText(affPath, encoding, error);
    if (aff.isEmpty() || !dictionary->parseAff(aff, error))
        return nullptr;
    const QString dic = readText(dicPath, encoding, error);
    if (dic.isEmpty() || !dictionary->parseDic(dic, error))
        return nullptr;
    return dictionary;
}

SpellDictionary::Flag SpellDictionary::parseFlag(QStringView text) const
{
    const Flags flags = parseFlags(text);
    return flags.empty() ? Flag(0) : flags.front();
}

SpellDictionary::Flags SpellDictionary::parseFlags(QStringView text) const
{
    Flags flags;
    switch (m_flagType) {
    case FlagType::Single:
    case FlagType::Utf8:
        for (const QChar c : text)
            flags.push_back(c.unicode());
        break;
    case FlagType::Long:
        for (qsizetype i = 0; i + 1 < text.size(); i += 2)
            flags.push_back(Flag((text[i].unicode() << 8) | (text[i + 1].unicode() & 0xFF)));
        break;
    case FlagType::Number:
        for (const QStringView number : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const uint value = number.toUInt(&ok);
            if (ok && value > 0 && value < 0x10000)
                flags.push_back(Flag(value));
        }
        break;
    }
    std::sort(flags.begin(), flags.end());
    flags.erase(std::unique(flags.begin(), flags.end()), flags.end());
    return flags;
}

bool SpellDictionary::parseAff(const QString &text, QString *error)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    // FLAG first: every other directive is read with it.
    for (const QString &raw : lines) {
        const QStringList f = fields(raw);
        if (f.size() >= 2 && f[0] == QLatin1String("FLAG")) {
            if (f[1] == QLatin1String("long"))
                m_flagType = FlagType::Long;
            else if (f[1] == QLatin1String("num"))
                m_flagType = FlagType::Number;
            else if (f[1] == QLatin1String("UTF-8"))
                m_flagType = FlagType::Utf8;
        }
    }
    const auto single = [this](const QStringList &f, Flag &target) {
        if (f.size() >= 2)
            target = parseFlag(f[1]);
    };
    for (qsizetype n = 0; n < lines.size(); ++n) {
        const QString line = lines[n].trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList f = fields(line);
        const QString &key = f[0];
        if (key == QLatin1String("NEEDAFFIX") || key == QLatin1String("PSEUDOROOT"))
            single(f, m_needAffix);
        else if (key == QLatin1String("FORBIDDENWORD"))
            single(f, m_forbidden);
        else if (key == QLatin1String("KEEPCASE"))
            single(f, m_keepCase);
        else if (key == QLatin1String("ONLYINCOMPOUND"))
            single(f, m_onlyInCompound);
        else if (key == QLatin1String("CIRCUMFIX"))
            single(f, m_circumfix);
        else if (key == QLatin1String("COMPOUNDFLAG"))
            single(f, m_compound);
        else if (key == QLatin1String("COMPOUNDBEGIN") || key == QLatin1String("COMPOUNDFIRST"))
            single(f, m_compoundBegin);
        else if (key == QLatin1String("COMPOUNDMIDDLE"))
            single(f, m_compoundMiddle);
        else if (key == QLatin1String("COMPOUNDEND") || key == QLatin1String("COMPOUNDLAST"))
            single(f, m_compoundEnd);
        else if (key == QLatin1String("COMPOUNDPERMITFLAG"))
            single(f, m_compoundPermit);
        else if (key == QLatin1String("COMPOUNDFORBIDFLAG"))
            single(f, m_compoundForbid);
        else if (key == QLatin1String("NOSUGGEST"))
            single(f, m_noSuggest);
        else if (key == QLatin1String("COMPOUNDMIN") && f.size() >= 2)
            m_compoundMin = std::max(1, f[1].toInt());
        else if (key == QLatin1String("COMPOUNDWORDMAX") && f.size() >= 2)
            m_compoundWordMax = f[1].toInt();
        else if (key == QLatin1String("CHECKSHARPS"))
            m_checkSharps = true;
        else if (key == QLatin1String("FULLSTRIP"))
            m_fullStrip = true;
        else if (key == QLatin1String("IGNORE") && f.size() >= 2)
            m_ignore = f[1];
        else if (key == QLatin1String("TRY") && f.size() >= 2)
            m_try = f[1];
        else if (key == QLatin1String("KEY") && f.size() >= 2)
            m_keys = f[1].split(QLatin1Char('|'), Qt::SkipEmptyParts);
        else if ((key == QLatin1String("ICONV") || key == QLatin1String("REP") || key == QLatin1String("MAP")) && f.size() == 2) {
            // A table: the count, then that many lines with the same key.
            const int count = f[1].toInt();
            for (int i = 0; i < count && n + 1 < lines.size(); ++i) {
                const QStringList entry = fields(lines[++n]);
                if (entry.size() < 2 || entry[0] != key)
                    continue;
                if (key == QLatin1String("MAP")) {
                    QStringList group; // characters, or (several) in parentheses
                    const QString &chars = entry[1];
                    for (qsizetype c = 0; c < chars.size(); ++c) {
                        if (chars[c] == QLatin1Char('(')) {
                            const qsizetype close = chars.indexOf(QLatin1Char(')'), c);
                            if (close < 0)
                                break;
                            group << chars.mid(c + 1, close - c - 1);
                            c = close;
                        } else {
                            group << QString(chars[c]);
                        }
                    }
                    m_map.push_back(group);
                } else if (entry.size() >= 3) {
                    QString from = entry[1];
                    QString to = entry[2];
                    from.replace(QLatin1Char('_'), QLatin1Char(' '));
                    to.replace(QLatin1Char('_'), QLatin1Char(' '));
                    (key == QLatin1String("REP") ? m_rep : m_iconv).emplace_back(from, to);
                }
            }
        } else if ((key == QLatin1String("PFX") || key == QLatin1String("SFX")) && f.size() >= 4) {
            const bool prefix = key == QLatin1String("PFX");
            const Flag flag = parseFlag(f[1]);
            const bool cross = f[2] == QLatin1String("Y");
            const int count = f[3].toInt();
            for (int i = 0; i < count && n + 1 < lines.size(); ++i) {
                const QStringList entry = fields(lines[++n]);
                if (entry.size() < 4 || entry[0] != key)
                    continue;
                Affix affix;
                affix.flag = flag;
                affix.cross = cross;
                affix.strip = entry[2] == QLatin1String("0") ? QString() : entry[2];
                QString add = entry[3];
                if (const qsizetype slash = add.indexOf(QLatin1Char('/')); slash >= 0) {
                    affix.continuation = parseFlags(QStringView(add).mid(slash + 1));
                    add.truncate(slash);
                }
                affix.add = add == QLatin1String("0") ? QString() : add;
                for (const QChar c : m_ignore)
                    affix.add.remove(c);
                const QString condition = entry.size() >= 5 ? entry[4] : QStringLiteral(".");
                for (qsizetype c = 0; c < condition.size(); ++c) {
                    Condition::Part part;
                    if (condition[c] == QLatin1Char('.')) {
                        part.any = true;
                    } else if (condition[c] == QLatin1Char('[')) {
                        const qsizetype close = condition.indexOf(QLatin1Char(']'), c);
                        if (close < 0)
                            break;
                        QString chars = condition.mid(c + 1, close - c - 1);
                        if (chars.startsWith(QLatin1Char('^'))) {
                            part.negate = true;
                            chars.remove(0, 1);
                        }
                        part.chars = chars;
                        c = close;
                    } else {
                        part.chars = QString(condition[c]);
                    }
                    affix.condition.parts.push_back(part);
                }
                std::vector<Affix> &list = prefix ? m_prefixes : m_suffixes;
                const int index = int(list.size());
                if (affix.add.isEmpty())
                    (prefix ? m_emptyPrefixes : m_emptySuffixes).push_back(index);
                else if (prefix)
                    m_prefixByFirst[affix.add.front()].push_back(index);
                else
                    m_suffixByLast[affix.add.back()].push_back(index);
                list.push_back(std::move(affix));
            }
        }
    }
    // Longest first, so "ss" is replaced before "s".
    std::sort(m_iconv.begin(), m_iconv.end(), [](const auto &a, const auto &b) { return a.first.size() > b.first.size(); });
    Q_UNUSED(error);
    return true;
}

bool SpellDictionary::parseDic(const QString &text, QString *error)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.isEmpty()) {
        if (error)
            *error = QStringLiteral("empty dictionary");
        return false;
    }
    m_words.reserve(lines.first().trimmed().toInt());
    for (qsizetype n = 1; n < lines.size(); ++n) {
        QStringView line = QStringView(lines[n]).trimmed();
        if (line.isEmpty())
            continue;
        // Morphology after a tab (or a space before "xx:" fields) is not used.
        if (const qsizetype tab = line.indexOf(QLatin1Char('\t')); tab >= 0)
            line = line.left(tab);
        // "word/flags"; "\/" is a slash in the word.
        qsizetype slash = -1;
        for (qsizetype i = 0; i < line.size(); ++i) {
            if (line[i] == QLatin1Char('\\') && i + 1 < line.size() && line[i + 1] == QLatin1Char('/')) {
                ++i;
                continue;
            }
            if (line[i] == QLatin1Char('/') && i > 0) {
                slash = i;
                break;
            }
        }
        QString word = (slash >= 0 ? line.left(slash) : line).toString();
        QStringView flagText = slash >= 0 ? line.mid(slash + 1) : QStringView();
        if (slash < 0) {
            // "word po:noun": a space before morphology.
            if (const qsizetype space = word.indexOf(QLatin1Char(' ')); space > 0 && word.indexOf(QLatin1Char(':'), space) > 0)
                word.truncate(space);
        } else if (const qsizetype space = flagText.indexOf(QLatin1Char(' ')); space >= 0) {
            flagText = flagText.left(space);
        }
        word.replace(QStringLiteral("\\/"), QStringLiteral("/"));
        for (const QChar c : m_ignore)
            word.remove(c);
        if (word.isEmpty())
            continue;
        m_words[word].push_back(parseFlags(flagText));
    }
    return true;
}

void SpellDictionary::addWord(const QString &word)
{
    if (!word.isEmpty())
        m_words[word].push_back(Flags());
}

// ---------------------------------------------------------------- checking

const std::vector<SpellDictionary::Flags> *SpellDictionary::lookup(QStringView word) const
{
    const auto it = m_words.constFind(word.toString());
    return it == m_words.constEnd() ? nullptr : &it.value();
}

bool SpellDictionary::analyze(QStringView word, const std::function<bool(const Analysis &)> &found) const
{
    // The root itself.
    if (const auto *roots = lookup(word)) {
        for (const Flags &flags : *roots) {
            Analysis analysis;
            analysis.root = &flags;
            if (found(analysis))
                return true;
        }
    }

    // Suffixes: one, or two (the inner one's continuation class allows the outer one).
    const auto suffixes = [this](QStringView w, const std::function<bool(const Affix &, const QString &)> &each) {
        const auto tryOne = [&](int index) {
            const Affix &affix = m_suffixes[size_t(index)];
            if (!w.endsWith(affix.add))
                return false;
            const qsizetype keep = w.size() - affix.add.size();
            if (keep <= 0 && !m_fullStrip)
                return false;
            const QString stem = w.left(keep).toString() + affix.strip;
            if (stem.isEmpty() || !affix.condition.matchesEnd(stem))
                return false;
            return each(affix, stem);
        };
        if (!w.isEmpty()) {
            if (const auto it = m_suffixByLast.constFind(w.back()); it != m_suffixByLast.constEnd()) {
                for (const int index : it.value()) {
                    if (tryOne(index))
                        return true;
                }
            }
        }
        for (const int index : m_emptySuffixes) {
            if (tryOne(index))
                return true;
        }
        return false;
    };
    const auto prefixes = [this](QStringView w, const std::function<bool(const Affix &, const QString &)> &each) {
        const auto tryOne = [&](int index) {
            const Affix &affix = m_prefixes[size_t(index)];
            if (!w.startsWith(affix.add))
                return false;
            const qsizetype keep = w.size() - affix.add.size();
            if (keep <= 0 && !m_fullStrip)
                return false;
            const QString stem = affix.strip + w.mid(affix.add.size()).toString();
            if (stem.isEmpty() || !affix.condition.matchesStart(stem))
                return false;
            return each(affix, stem);
        };
        if (!w.isEmpty()) {
            if (const auto it = m_prefixByFirst.constFind(w.front()); it != m_prefixByFirst.constEnd()) {
                for (const int index : it.value()) {
                    if (tryOne(index))
                        return true;
                }
            }
        }
        for (const int index : m_emptyPrefixes) {
            if (tryOne(index))
                return true;
        }
        return false;
    };
    const auto merged = [](const Flags &a, const Flags &b) {
        Flags result = a;
        result += b;
        std::sort(result.begin(), result.end());
        return result;
    };
    const auto permits = [this](const Affix &affix) { return has(affix.continuation, m_compoundPermit); };
    const auto forbids = [this](const Affix &affix) { return has(affix.continuation, m_compoundForbid); };
    const auto circumfix = [this](const Affix &affix) { return has(affix.continuation, m_circumfix); };

    // root + suffix, root + suffix + suffix
    if (suffixes(word, [&](const Affix &outer, const QString &stem) {
            if (const auto *roots = lookup(stem)) {
                for (const Flags &flags : *roots) {
                    if (!has(flags, outer.flag) || circumfix(outer))
                        continue;
                    Analysis analysis;
                    analysis.root = &flags;
                    analysis.continuation = outer.continuation;
                    analysis.suffixes = 1;
                    analysis.affixesPermitCompound = permits(outer);
                    analysis.affixForbidsCompound = forbids(outer);
                    if (found(analysis))
                        return true;
                }
            }
            return suffixes(stem, [&](const Affix &inner, const QString &root) {
                if (!has(inner.continuation, outer.flag) || circumfix(inner) || circumfix(outer))
                    return false;
                const auto *roots = lookup(root);
                if (!roots)
                    return false;
                for (const Flags &flags : *roots) {
                    if (!has(flags, inner.flag))
                        continue;
                    Analysis analysis;
                    analysis.root = &flags;
                    analysis.continuation = merged(inner.continuation, outer.continuation);
                    analysis.suffixes = 2;
                    analysis.affixesPermitCompound = permits(inner) && permits(outer);
                    analysis.affixForbidsCompound = forbids(inner) || forbids(outer);
                    if (found(analysis))
                        return true;
                }
                return false;
            });
        }))
        return true;

    // prefix + root, prefix + root + suffix (cross product, or a suffix that allows the prefix)
    return prefixes(word, [&](const Affix &prefix, const QString &rest) {
        if (const auto *roots = lookup(rest); roots && !circumfix(prefix)) {
            for (const Flags &flags : *roots) {
                if (!has(flags, prefix.flag))
                    continue;
                Analysis analysis;
                analysis.root = &flags;
                analysis.continuation = prefix.continuation;
                analysis.prefixes = 1;
                analysis.affixesPermitCompound = permits(prefix);
                analysis.affixForbidsCompound = forbids(prefix);
                if (found(analysis))
                    return true;
            }
        }
        return suffixes(rest, [&](const Affix &suffix, const QString &root) {
            const bool allowed = (prefix.cross && suffix.cross) || has(suffix.continuation, prefix.flag);
            if (!allowed || circumfix(prefix) != circumfix(suffix))
                return false;
            const auto *roots = lookup(root);
            if (!roots)
                return false;
            for (const Flags &flags : *roots) {
                const bool flagged = has(flags, suffix.flag) && (has(flags, prefix.flag) || has(suffix.continuation, prefix.flag));
                if (!flagged)
                    continue;
                Analysis analysis;
                analysis.root = &flags;
                analysis.continuation = merged(prefix.continuation, suffix.continuation);
                analysis.prefixes = 1;
                analysis.suffixes = 1;
                analysis.affixesPermitCompound = permits(prefix) && permits(suffix);
                analysis.affixForbidsCompound = forbids(prefix) || forbids(suffix);
                if (found(analysis))
                    return true;
            }
            return false;
        });
    });
}

bool SpellDictionary::valid(const Analysis &analysis, Part part) const
{
    const Flags &root = *analysis.root;
    const int affixes = analysis.prefixes + analysis.suffixes;
    if (has(root, m_forbidden))
        return false;
    if (has(root, m_needAffix) && affixes == 0)
        return false;
    // An affix whose continuation needs another affix (e.g. a stem form of a compound).
    if (has(analysis.continuation, m_needAffix) && affixes < 2 && part == Part::Single)
        return false;
    const auto flagged = [&](Flag flag) { return has(root, flag) || has(analysis.continuation, flag); };
    if (part == Part::Single)
        return !flagged(m_onlyInCompound);
    if (analysis.affixForbidsCompound)
        return false;
    // Affixes inside a compound need the permit flag: prefixes on the first part and suffixes
    // on the last part are allowed anyway.
    if (!analysis.affixesPermitCompound) {
        if ((analysis.suffixes > 0 && part != Part::Last) || (analysis.prefixes > 0 && part != Part::First))
            return false;
    }
    switch (part) {
    case Part::First: return flagged(m_compound) || flagged(m_compoundBegin);
    case Part::Middle: return flagged(m_compound) || flagged(m_compoundMiddle);
    case Part::Last: return flagged(m_compound) || flagged(m_compoundEnd);
    case Part::Single: break;
    }
    return false;
}

bool SpellDictionary::checkPart(QStringView word, Part part) const
{
    if (!t_partCache)
        return analyze(word, [&](const Analysis &analysis) { return valid(analysis, part); });
    QString key;
    key.reserve(word.size() + 1);
    key += QChar(u'0' + int(part));
    key += word;
    if (const auto it = t_partCache->constFind(key); it != t_partCache->constEnd())
        return it.value();
    const bool result = analyze(word, [&](const Analysis &analysis) { return valid(analysis, part); });
    t_partCache->insert(key, result);
    return result;
}

bool SpellDictionary::checkCompound(QStringView word, int words) const
{
    if (!m_compound && !m_compoundBegin)
        return false;
    if (m_compoundWordMax > 0 && words >= m_compoundWordMax)
        return false;
    // Without COMPOUNDWORDMAX a long chain of short words ("aaaa...") went one level deeper per
    // part, until the stack overflowed, and tried ever more splits: no real compound has more
    // than 12 parts or 100 letters.
    if (words >= 12 || word.size() > 100)
        return false;
    const qsizetype min = std::max<qsizetype>(m_compoundMin, 1);
    for (qsizetype split = min; split + min <= word.size(); ++split) {
        const QStringView head = word.left(split);
        if (!checkPart(head, words == 0 ? Part::First : Part::Middle))
            continue;
        const QStringView tail = word.mid(split);
        if (checkPart(tail, Part::Last) || checkCompound(tail, words + 1))
            return true;
        // German nouns inside a compound start with a small letter: "Haustür" is "Haus" + "Tür".
        if (tail.front().isLower()) {
            QString capital = tail.toString();
            capital[0] = capital[0].toUpper();
            if (checkPart(capital, Part::Last) || checkCompound(capital, words + 1))
                return true;
        }
    }
    return false;
}

bool SpellDictionary::checkCase(QStringView word) const
{
    return checkPart(word, Part::Single) || checkCompound(word, 0);
}

QString SpellDictionary::convertInput(QStringView word) const
{
    QString result = word.toString();
    for (const QChar c : m_ignore)
        result.remove(c);
    if (!m_iconv.empty()) {
        QString converted;
        for (qsizetype i = 0; i < result.size();) {
            bool replaced = false;
            for (const auto &[from, to] : m_iconv) {
                if (QStringView(result).mid(i).startsWith(from)) {
                    converted += to;
                    i += from.size();
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                converted += result[i++];
        }
        result = converted;
    }
    return result;
}

bool SpellDictionary::check(QStringView input) const
{
    const QString word = convertInput(input);
    if (word.isEmpty())
        return true;
    if (checkCase(word))
        return true;
    // A dictionary word typed with a capital (sentence start) or all in capitals; KEEPCASE
    // words keep their case.
    const auto keeps = [this](const QString &w) {
        const auto *roots = lookup(w);
        return roots && std::any_of(roots->begin(), roots->end(), [this](const Flags &f) { return has(f, m_keepCase); });
    };
    const QString lower = word.toLower();
    if (word.front().isUpper() && word.mid(1) == lower.mid(1)) { // "Haus" typed at the start of a sentence
        if (!keeps(lower) && checkCase(lower))
            return true;
    }
    if (isAllUpper(word) && word.size() > 1) {
        QString title = lower;
        title[0] = title[0].toUpper();
        if ((!keeps(title) && checkCase(title)) || (!keeps(lower) && checkCase(lower)))
            return true;
        // German: "STRASSE" is "Straße".
        if (m_checkSharps && word.contains(QStringLiteral("SS"))) {
            for (qsizetype at = lower.indexOf(QStringLiteral("ss")); at >= 0; at = lower.indexOf(QStringLiteral("ss"), at + 1)) {
                QString sharp = lower;
                sharp.replace(at, 2, QChar(0x00DF));
                QString sharpTitle = sharp;
                sharpTitle[0] = sharpTitle[0].toUpper();
                if (checkCase(sharp) || checkCase(sharpTitle))
                    return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------- suggestions

namespace {

// Edits between two words (insert, delete, replace, swap two neighbours), ignoring case.
int distance(const QString &a, const QString &b)
{
    const QString x = a.toLower();
    const QString y = b.toLower();
    const qsizetype n = x.size();
    const qsizetype m = y.size();
    std::vector<std::vector<int>> d(size_t(n + 1), std::vector<int>(size_t(m + 1)));
    for (qsizetype i = 0; i <= n; ++i)
        d[size_t(i)][0] = int(i);
    for (qsizetype j = 0; j <= m; ++j)
        d[0][size_t(j)] = int(j);
    for (qsizetype i = 1; i <= n; ++i) {
        for (qsizetype j = 1; j <= m; ++j) {
            const int cost = x[i - 1] == y[j - 1] ? 0 : 1;
            int best = std::min({d[size_t(i - 1)][size_t(j)] + 1, d[size_t(i)][size_t(j - 1)] + 1, d[size_t(i - 1)][size_t(j - 1)] + cost});
            if (i > 1 && j > 1 && x[i - 1] == y[j - 2] && x[i - 2] == y[j - 1])
                best = std::min(best, d[size_t(i - 2)][size_t(j - 2)] + 1);
            d[size_t(i)][size_t(j)] = best;
        }
    }
    return d[size_t(n)][size_t(m)];
}

} // namespace

QStringList SpellDictionary::suggest(QStringView input, int max, int budgetMs) const
{
    const QString word = input.toString();
    QStringList result;
    const int wanted = max;
    max = std::max(max * 3, 12); // more candidates than shown: the closest ones win below
    QHash<QString, bool> cache;
    QHash<QString, bool> *outer = std::exchange(t_partCache, &cache);
    const auto restore = qScopeGuard([outer] { t_partCache = outer; });
    QElapsedTimer timer;
    timer.start();
    QSet<QString> tried;
    const auto offer = [&](const QString &candidate) {
        if (result.size() >= max || candidate.isEmpty() || candidate == word || result.contains(candidate))
            return;
        if (budgetMs > 0 && timer.elapsed() > budgetMs)
            return;
        if (tried.contains(candidate))
            return;
        tried.insert(candidate);
        // Two words ("thankyou" -> "thank you"): both must be right.
        if (candidate.contains(QLatin1Char(' '))) {
            const QStringList parts = candidate.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (parts.size() < 2 || !std::all_of(parts.begin(), parts.end(), [this](const QString &p) { return check(p); }))
                return;
        } else if (!check(candidate)) {
            return;
        }
        result << candidate;
    };
    // Case: "berlin" -> "Berlin".
    {
        QString title = word.toLower();
        if (!title.isEmpty())
            title[0] = title[0].toUpper();
        offer(title);
        offer(word.toLower());
    }
    // REP: typical mistakes of the language ("f" -> "ph", "ae" -> "ä" ...).
    for (const auto &[from, to] : m_rep) {
        QString pattern = from;
        const bool atStart = pattern.startsWith(QLatin1Char('^'));
        const bool atEnd = pattern.endsWith(QLatin1Char('$'));
        if (atStart)
            pattern.remove(0, 1);
        if (atEnd)
            pattern.chop(1);
        if (pattern.isEmpty())
            continue;
        for (qsizetype at = word.indexOf(pattern); at >= 0; at = word.indexOf(pattern, at + 1)) {
            if ((atStart && at != 0) || (atEnd && at + pattern.size() != word.size()))
                continue;
            QString candidate = word;
            candidate.replace(at, pattern.size(), to);
            offer(candidate);
        }
    }
    // MAP: related characters ("a" -> "ä").
    for (const QStringList &group : m_map) {
        for (const QString &from : group) {
            for (qsizetype at = word.indexOf(from); at >= 0; at = word.indexOf(from, at + 1)) {
                for (const QString &to : group) {
                    if (to == from)
                        continue;
                    QString candidate = word;
                    candidate.replace(at, from.size(), to);
                    offer(candidate);
                }
            }
        }
    }
    // Swapped neighbours ("teh" -> "the").
    for (qsizetype i = 0; i + 1 < word.size(); ++i) {
        QString candidate = word;
        std::swap(candidate[i], candidate[i + 1]);
        offer(candidate);
    }
    // KEY: a neighbouring key on the keyboard.
    for (qsizetype i = 0; i < word.size(); ++i) {
        for (const QString &row : m_keys) {
            const qsizetype at = row.indexOf(word[i].toLower());
            if (at < 0)
                continue;
            for (const qsizetype near : {at - 1, at + 1}) {
                if (near < 0 || near >= row.size())
                    continue;
                QString candidate = word;
                candidate[i] = word[i].isUpper() ? row[near].toUpper() : row[near];
                offer(candidate);
            }
        }
    }
    // A missing, an extra or a wrong letter (TRY lists the letters by frequency).
    const QString letters = m_try.isEmpty() ? QStringLiteral("esianrtolcdugmphbyfvkwz") : m_try;
    for (qsizetype i = 0; i < word.size(); ++i) {
        QString candidate = word;
        candidate.remove(i, 1);
        offer(candidate);
    }
    for (const QChar c : letters) {
        for (qsizetype i = 0; i <= word.size(); ++i) {
            QString candidate = word;
            candidate.insert(i, c);
            offer(candidate);
        }
    }
    for (const QChar c : letters) {
        for (qsizetype i = 0; i < word.size(); ++i) {
            if (word[i] == c)
                continue;
            QString candidate = word;
            candidate[i] = c;
            offer(candidate);
        }
    }
    // Two words run together.
    for (qsizetype i = 1; i + 1 < word.size(); ++i)
        offer(word.left(i) + QLatin1Char(' ') + word.mid(i));
    // The closest first (fewest edits; a case-only change counts nothing); among equals the
    // order they were found in (likely mistakes such as REP and MAP first).
    const auto score = [&word](const QString &candidate) {
        if (candidate.compare(word, Qt::CaseInsensitive) == 0)
            return 0;
        return distance(word, candidate) * 2 + (candidate.contains(QLatin1Char(' ')) ? 1 : 0);
    };
    std::stable_sort(result.begin(), result.end(), [&score](const QString &a, const QString &b) { return score(a) < score(b); });
    if (result.size() > wanted)
        result.erase(result.begin() + wanted, result.end());
    // NOSUGGEST words are right but never offered.
    if (m_noSuggest) {
        result.erase(std::remove_if(result.begin(), result.end(), [this](const QString &s) {
                         const auto *roots = lookup(s);
                         return roots && std::all_of(roots->begin(), roots->end(), [this](const Flags &f) { return has(f, m_noSuggest); });
                     }),
                     result.end());
    }
    return result;
}

} // namespace wplus
