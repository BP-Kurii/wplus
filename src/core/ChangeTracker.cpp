#include "ChangeTracker.h"

#include <algorithm>

namespace wplus {

void ChangeTracker::applyEdit(qint64 firstLine, qint64 removedLines, qint64 insertedLines)
{
    const qint64 oldLast = firstLine + removedLines;
    const qint64 delta = insertedLines - removedLines;

    std::vector<Range> result;
    result.reserve(m_ranges.size() + 2);
    for (const Range &range : m_ranges) {
        if (range.last < firstLine) {
            result.push_back(range);
        } else if (range.first > oldLast) {
            result.push_back({range.first + delta, range.last + delta, range.state});
        } else {
            if (range.first < firstLine)
                result.push_back({range.first, firstLine - 1, range.state});
            if (range.last > oldLast)
                result.push_back({oldLast + 1 + delta, range.last + delta, range.state});
        }
    }
    result.push_back({firstLine, firstLine + insertedLines, State::Modified});
    m_ranges = std::move(result);
    normalize();
}

void ChangeTracker::markSaved()
{
    for (Range &range : m_ranges)
        range.state = State::Saved;
    normalize();
}

ChangeTracker::State ChangeTracker::stateAt(qint64 line) const
{
    auto it = std::upper_bound(m_ranges.begin(), m_ranges.end(), line,
                               [](qint64 value, const Range &range) { return value < range.first; });
    if (it == m_ranges.begin())
        return State::Unchanged;
    --it;
    return line <= it->last ? it->state : State::Unchanged;
}

void ChangeTracker::normalize()
{
    std::sort(m_ranges.begin(), m_ranges.end(),
              [](const Range &a, const Range &b) { return a.first < b.first; });
    std::vector<Range> merged;
    merged.reserve(m_ranges.size());
    for (const Range &range : m_ranges) {
        if (!merged.empty() && merged.back().state == range.state && merged.back().last + 1 >= range.first)
            merged.back().last = std::max(merged.back().last, range.last);
        else
            merged.push_back(range);
    }
    m_ranges = std::move(merged);
}

} // namespace wplus
