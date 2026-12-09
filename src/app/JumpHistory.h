#pragma once

#include <QString>

#include <optional>
#include <vector>

namespace wplus {

// A place in a document tab: the tab's id and a byte offset.
struct JumpPosition
{
    QString tab;
    qint64 offset = 0;

    bool operator==(const JumpPosition &) const = default;
};

// Back/forward through the places the caret jumped from, like a browser's history:
// a jump pushes the place it left, Back returns there and remembers where it came from for
// Forward, a new jump clears Forward. Offsets follow the edits of their tab.
class JumpHistory
{
public:
    static constexpr int kMaxEntries = 50;

    void push(const JumpPosition &left);
    // The place to go to; `current` is remembered for the other direction.
    std::optional<JumpPosition> back(const JumpPosition &current);
    std::optional<JumpPosition> forward(const JumpPosition &current);
    bool canGoBack() const { return !m_back.empty(); }
    bool canGoForward() const { return !m_forward.empty(); }

    // [position, position + removed) of `tab` became `inserted` bytes.
    void edited(const QString &tab, qint64 position, qint64 removed, qint64 inserted);
    void removeTab(const QString &tab);
    // From the session: both lists in the order of backEntries()/forwardEntries().
    void restore(std::vector<JumpPosition> back, std::vector<JumpPosition> forward);

    const std::vector<JumpPosition> &backEntries() const { return m_back; }
    const std::vector<JumpPosition> &forwardEntries() const { return m_forward; }

private:
    static std::optional<JumpPosition> step(std::vector<JumpPosition> &from, std::vector<JumpPosition> &to,
                                            const JumpPosition &current);

    std::vector<JumpPosition> m_back;    // the most recent at the end
    std::vector<JumpPosition> m_forward; // the next at the end
};

} // namespace wplus
