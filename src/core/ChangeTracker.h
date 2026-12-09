#pragma once

#include "core/wplus_core_export.h"

#include <QtGlobal>

#include <vector>

namespace wplus {

// Per-line change state for the change bar: changed but unsaved,
// changed and saved, or unchanged. Only changed line ranges are stored.
class WPLUS_CORE_EXPORT ChangeTracker
{
public:
    enum class State : quint8 { Unchanged, Modified, Saved };

    void clear() { m_ranges.clear(); }

    // Old lines [firstLine, firstLine + removedLines] were replaced by
    // new lines [firstLine, firstLine + insertedLines]; all of those are modified.
    void applyEdit(qint64 firstLine, qint64 removedLines, qint64 insertedLines);
    void markSaved();
    State stateAt(qint64 line) const;

private:
    struct Range
    {
        qint64 first; // inclusive
        qint64 last;  // inclusive
        State state;
    };
    void normalize();

    std::vector<Range> m_ranges; // sorted, non-overlapping, never Unchanged
};

} // namespace wplus
