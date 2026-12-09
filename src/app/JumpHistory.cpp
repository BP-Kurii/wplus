#include "JumpHistory.h"

#include <algorithm>

namespace wplus {

void JumpHistory::push(const JumpPosition &left)
{
    m_forward.clear();
    if (!m_back.empty() && m_back.back() == left)
        return;
    m_back.push_back(left);
    if (int(m_back.size()) > kMaxEntries)
        m_back.erase(m_back.begin());
}

std::optional<JumpPosition> JumpHistory::step(std::vector<JumpPosition> &from, std::vector<JumpPosition> &to,
                                              const JumpPosition &current)
{
    // Entries equal to where the caret already is would be a step without movement.
    while (!from.empty() && from.back() == current)
        from.pop_back();
    if (from.empty())
        return std::nullopt;
    const JumpPosition target = from.back();
    from.pop_back();
    if (to.empty() || !(to.back() == current))
        to.push_back(current);
    if (int(to.size()) > kMaxEntries)
        to.erase(to.begin());
    return target;
}

std::optional<JumpPosition> JumpHistory::back(const JumpPosition &current)
{
    return step(m_back, m_forward, current);
}

std::optional<JumpPosition> JumpHistory::forward(const JumpPosition &current)
{
    return step(m_forward, m_back, current);
}

void JumpHistory::edited(const QString &tab, qint64 position, qint64 removed, qint64 inserted)
{
    const auto follow = [&](std::vector<JumpPosition> &entries) {
        for (JumpPosition &entry : entries) {
            if (entry.tab != tab || entry.offset <= position)
                continue;
            entry.offset = entry.offset >= position + removed ? entry.offset + inserted - removed : position;
        }
    };
    follow(m_back);
    follow(m_forward);
}

void JumpHistory::restore(std::vector<JumpPosition> back, std::vector<JumpPosition> forward)
{
    m_back = std::move(back);
    m_forward = std::move(forward);
    for (std::vector<JumpPosition> *entries : {&m_back, &m_forward}) {
        if (int(entries->size()) > kMaxEntries)
            entries->erase(entries->begin(), entries->end() - kMaxEntries);
    }
}

void JumpHistory::removeTab(const QString &tab)
{
    const auto remove = [&](std::vector<JumpPosition> &entries) {
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const JumpPosition &e) { return e.tab == tab; }),
                      entries.end());
        // Neighbours that became equal are one place.
        entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
    };
    remove(m_back);
    remove(m_forward);
}

} // namespace wplus
