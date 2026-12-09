#include "DisplayFilterSet.h"

#include <algorithm>

namespace wplus {

void DisplayFilterSet::add(DisplayFilter *filter)
{
    if (filter && std::find(m_filters.begin(), m_filters.end(), filter) == m_filters.end()) {
        m_filters.push_back(filter);
        emit changed();
    }
}

void DisplayFilterSet::remove(DisplayFilter *filter)
{
    const auto it = std::find(m_filters.begin(), m_filters.end(), filter);
    if (it != m_filters.end()) {
        m_filters.erase(it);
        emit changed();
    }
}

void DisplayFilterSet::setSuspended(bool suspended)
{
    if (suspended != m_suspended) {
        m_suspended = suspended;
        emit changed();
    }
}

std::vector<FilterRange> DisplayFilterSet::ranges(QStringView line) const
{
    std::vector<FilterRange> all;
    for (const DisplayFilter *filter : m_filters) {
        for (const FilterRange &range : filter->filter(line)) {
            const qsizetype start = std::clamp<qsizetype>(range.start, 0, line.size());
            const qsizetype end = std::clamp<qsizetype>(range.start + range.length, start, line.size());
            if (end > start)
                all.push_back({start, end - start, range.style});
        }
    }
    std::sort(all.begin(), all.end(), [](const FilterRange &a, const FilterRange &b) { return a.start < b.start; });
    return all;
}

QString DisplayFilterSet::mask(const QString &line) const
{
    QString masked = line;
    for (const FilterRange &range : ranges(line)) {
        const QChar replacement = range.style == FilterStyle::Blackout ? QChar(0x2588) : QChar(u'*');
        for (qsizetype i = range.start; i < range.start + range.length; ++i) {
            // Keep blackout where filters overlap.
            if (masked.at(i) != QChar(0x2588))
                masked[i] = replacement;
        }
    }
    return masked;
}

} // namespace wplus
