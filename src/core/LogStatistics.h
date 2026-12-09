#pragma once

#include "core/wplus_core_export.h"

#include <wplus/LogLevel.h>

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QRegularExpression>

#include <vector>

namespace wplus {

// The error statistics of a log: entries that differ only in their variable parts are
// one group. Each entry's first line is masked (time stamp removed; numbers, IDs and GUIDs, IP
// and hex addresses, and the user's expressions replaced), split into words, and merged with a
// similar group of the same level and length (a simplified Drain: words that differ become
// "<*>"). At most maxGroups groups; later new ones count as "other entries".
//
// Filled by scanLog on a worker thread; readers on other threads lock mutex().
class WPLUS_CORE_EXPORT LogStatistics
{
public:
    struct Options
    {
        std::vector<QRegularExpression> variableParts; // the user's: matches become "<*>"
        size_t maxGroups = 10000;
        size_t maxOccurrences = 5'000'000; // offsets kept for "show all occurrences", in total
    };
    struct Group
    {
        QByteArray pattern; // the words, joined by blanks; empty: the "other entries" group
        LogLevel level = LogLevel::None;
        qint64 count = 0;
        qint64 firstOffset = 0;
        qint64 firstLine = 0;
        qint64 lastOffset = 0;
        qint64 lastLine = 0;
        std::vector<qint64> offsets; // the entries' line starts (may stop at maxOccurrences)
        std::vector<qint64> lines;
    };

    LogStatistics();
    explicit LogStatistics(Options options);

    // One entry: its first line (without line ending), level, offset and line number.
    void add(QByteArrayView line, LogLevel level, qint64 offset, qint64 lineNumber);
    const std::vector<Group> &groups() const { return m_groups; }
    bool occurrencesComplete() const { return m_storedOccurrences < m_options.maxOccurrences; }
    QMutex &mutex() const { return m_mutex; }

    // The masked words of a line (for tests and the patterns of new groups).
    static std::vector<QByteArray> maskedWords(QByteArrayView line, const std::vector<QRegularExpression> &variableParts);

private:
    Options m_options;
    std::vector<Group> m_groups;
    std::vector<std::vector<QByteArray>> m_words;  // per group: its pattern's words
    QHash<QByteArray, std::vector<int>> m_buckets; // level, word count, first word -> groups
    int m_other = -1;
    size_t m_storedOccurrences = 0;
    QByteArray m_buffer; // reused for each entry: its masked words
    std::vector<std::pair<int, int>> m_spans;
    QByteArray m_key;
    mutable QMutex m_mutex;
};

} // namespace wplus
