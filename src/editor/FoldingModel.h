#pragma once

#include "editor/wplus_editor_export.h"

#include <QtGlobal>

#include <utility>
#include <vector>

namespace wplus {

// Which lines of a document are folded away. A fold keeps its first
// line (the header) visible and hides the lines after it up to `end`. Folds
// may nest; a fold inside a folded one stays folded when the outer one opens.
//
// "Visible index" counts only lines that are not hidden; the editor's
// vertical scroll bar works in visible indexes.
class WPLUS_EDITOR_EXPORT FoldingModel
{
public:
    struct Fold
    {
        qint64 start; // header line, stays visible
        qint64 end;   // last hidden line (inclusive), > start
        bool operator==(const Fold &) const = default;
    };

    bool isEmpty() const { return m_folds.empty(); }
    const std::vector<Fold> &folds() const { return m_folds; } // sorted by start
    bool fold(qint64 start, qint64 end);
    bool unfold(qint64 start);
    bool isFolded(qint64 start) const;
    void clear();
    // Opens every fold that hides `line`. Returns true if something changed.
    bool unfoldContaining(qint64 line);

    bool isHidden(qint64 line) const;
    qint64 hiddenCount() const { return m_hiddenTotal; }
    // For a hidden line: the visible index of the header that hides it.
    qint64 visibleIndex(qint64 line) const;
    qint64 lineAtVisibleIndex(qint64 index) const;
    qint64 nextVisible(qint64 line) const;     // may be >= the line count
    qint64 previousVisible(qint64 line) const; // -1 if there is none

    // Lines [first, first + removed] were replaced by [first, first + inserted]
    // (see Document::linesEdited). Folds below move; folds the edit touches
    // are opened, except for edits inside a single header line.
    void onLinesEdited(qint64 first, qint64 removed, qint64 inserted);

private:
    void rebuild();

    std::vector<Fold> m_folds;
    std::vector<std::pair<qint64, qint64>> m_hidden; // merged hidden ranges [first, last], sorted
    std::vector<qint64> m_hiddenBefore;              // hidden lines before each range
    qint64 m_hiddenTotal = 0;
};

} // namespace wplus
