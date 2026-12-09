#include "FoldingModel.h"

#include <algorithm>

namespace wplus {

bool FoldingModel::fold(qint64 start, qint64 end)
{
    if (start < 0 || end <= start)
        return false;
    const auto it = std::lower_bound(m_folds.begin(), m_folds.end(), start,
                                     [](const Fold &fold, qint64 value) { return fold.start < value; });
    if (it != m_folds.end() && it->start == start) {
        if (it->end == end)
            return false;
        it->end = end;
    } else {
        m_folds.insert(it, {start, end});
    }
    rebuild();
    return true;
}

bool FoldingModel::unfold(qint64 start)
{
    const auto it = std::find_if(m_folds.begin(), m_folds.end(), [start](const Fold &fold) { return fold.start == start; });
    if (it == m_folds.end())
        return false;
    m_folds.erase(it);
    rebuild();
    return true;
}

bool FoldingModel::isFolded(qint64 start) const
{
    const auto it = std::lower_bound(m_folds.begin(), m_folds.end(), start,
                                     [](const Fold &fold, qint64 value) { return fold.start < value; });
    return it != m_folds.end() && it->start == start;
}

void FoldingModel::clear()
{
    m_folds.clear();
    rebuild();
}

bool FoldingModel::unfoldContaining(qint64 line)
{
    const auto before = m_folds.size();
    std::erase_if(m_folds, [line](const Fold &fold) { return fold.start < line && line <= fold.end; });
    if (m_folds.size() == before)
        return false;
    rebuild();
    return true;
}

void FoldingModel::rebuild()
{
    m_hidden.clear();
    m_hiddenBefore.clear();
    m_hiddenTotal = 0;
    for (const Fold &fold : m_folds) { // sorted by start, so ranges can be merged in one pass
        if (!m_hidden.empty() && fold.start <= m_hidden.back().second) {
            // The header is hidden by the previous range: nested (or overlapping) fold.
            m_hidden.back().second = std::max(m_hidden.back().second, fold.end);
            continue;
        }
        m_hidden.emplace_back(fold.start + 1, fold.end);
    }
    for (const auto &[first, last] : m_hidden) {
        m_hiddenBefore.push_back(m_hiddenTotal);
        m_hiddenTotal += last - first + 1;
    }
}

bool FoldingModel::isHidden(qint64 line) const
{
    const auto it = std::upper_bound(m_hidden.begin(), m_hidden.end(), line,
                                     [](qint64 value, const auto &range) { return value < range.first; });
    return it != m_hidden.begin() && line <= std::prev(it)->second;
}

qint64 FoldingModel::visibleIndex(qint64 line) const
{
    auto it = std::upper_bound(m_hidden.begin(), m_hidden.end(), line,
                               [](qint64 value, const auto &range) { return value < range.first; });
    if (it == m_hidden.begin())
        return line;
    const size_t r = size_t(std::prev(it) - m_hidden.begin());
    const auto &[first, last] = m_hidden[r];
    if (line <= last)
        return first - 1 - m_hiddenBefore[r]; // hidden: its header
    return line - m_hiddenBefore[r] - (last - first + 1);
}

qint64 FoldingModel::lineAtVisibleIndex(qint64 index) const
{
    // The last range whose hidden lines come before visible index `index`.
    qint64 line = index;
    size_t lo = 0;
    size_t hi = m_hidden.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (m_hidden[mid].first - m_hiddenBefore[mid] <= index)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo > 0) {
        const size_t r = lo - 1;
        line = index + m_hiddenBefore[r] + (m_hidden[r].second - m_hidden[r].first + 1);
    }
    return line;
}

qint64 FoldingModel::nextVisible(qint64 line) const
{
    const qint64 next = line + 1;
    const auto it = std::upper_bound(m_hidden.begin(), m_hidden.end(), next,
                                     [](qint64 value, const auto &range) { return value < range.first; });
    if (it != m_hidden.begin() && next <= std::prev(it)->second)
        return std::prev(it)->second + 1;
    return next;
}

qint64 FoldingModel::previousVisible(qint64 line) const
{
    const qint64 previous = line - 1;
    if (previous < 0)
        return -1;
    const auto it = std::upper_bound(m_hidden.begin(), m_hidden.end(), previous,
                                     [](qint64 value, const auto &range) { return value < range.first; });
    if (it != m_hidden.begin() && previous <= std::prev(it)->second)
        return std::prev(it)->first - 1;
    return previous;
}

void FoldingModel::onLinesEdited(qint64 first, qint64 removed, qint64 inserted)
{
    if (m_folds.empty())
        return;
    const qint64 delta = inserted - removed;
    const qint64 lastTouched = first + removed;
    std::vector<Fold> kept;
    for (Fold fold : m_folds) {
        if (first > fold.end) {
            kept.push_back(fold); // edit below the fold
        } else if (lastTouched < fold.start) {
            fold.start += delta; // edit above the fold
            fold.end += delta;
            kept.push_back(fold);
        } else if (removed == 0 && inserted == 0 && first == fold.start) {
            kept.push_back(fold); // typing in the header line
        }
        // otherwise the edit touches the folded block: open it
    }
    m_folds = std::move(kept);
    rebuild();
}

} // namespace wplus
