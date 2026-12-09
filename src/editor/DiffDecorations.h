#pragma once

#include "editor/wplus_editor_export.h"

#include "core/TextDiff.h"

#include <QHash>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace wplus {

// One side of a comparison as an EditorView shows it: the state of each line,
// filler rows that keep both sides aligned, and the changed words of changed lines.
class WPLUS_EDITOR_EXPORT DiffDecorations
{
public:
    enum class LineState : quint8 {
        Equal,
        Changed, // differs from its counterpart
        Only,    // only on this side (deleted on the left, inserted on the right)
    };

    // `otherLine` returns a line of the other side (for the words that changed).
    DiffDecorations(std::shared_ptr<const DiffResult> result, bool left, DiffOptions options,
                    std::function<QByteArray(qint64 line)> otherLine);

    const DiffResult &result() const { return *m_result; }
    bool isLeft() const { return m_left; }
    LineState stateOf(qint64 line) const;
    // Filler rows above `line`, and after the last line.
    int gapBefore(qint64 line) const { return m_gaps.value(line, 0); }
    int gapAtEnd() const { return m_gapAtEnd; }
    // Scrolling both sides level: display rows above the filler of `line` (its own and
    // all earlier lines and filler rows), and the line at such a row with the rows into it.
    qint64 rowsBefore(qint64 line) const;
    std::pair<qint64, qint64> lineAtRow(qint64 row) const;

    // The changed parts of a changed line whose bytes (without line ending) are `bytes`.
    std::vector<std::pair<qsizetype, qsizetype>> changedWords(qint64 line, QByteArrayView bytes) const;

    // The difference shown as the current one (Parallel → Next Difference), -1: none.
    int currentBlock() const { return m_currentBlock; }
    void setCurrentBlock(int block) { m_currentBlock = block; }

private:
    std::shared_ptr<const DiffResult> m_result;
    bool m_left;
    DiffOptions m_options;
    std::function<QByteArray(qint64)> m_otherLine;
    QHash<qint64, int> m_gaps;
    int m_gapAtEnd = 0;
    qint64 m_lines = 0;
    std::vector<qint64> m_gapLines;  // lines with filler rows, ascending
    std::vector<qint64> m_gapPrefix; // filler rows above m_gapLines[i] (excluding its own)
    int m_currentBlock = -1;
    mutable QHash<qint64, std::vector<std::pair<qsizetype, qsizetype>>> m_words;
};

} // namespace wplus
