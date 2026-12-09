#pragma once

#include "core/wplus_core_export.h"

#include "PieceTable.h"

#include <QByteArray>

#include <vector>

namespace wplus {

// Sparse line index: only every `interval`-th line start is stored
// as a checkpoint. Other line starts are found by scanning forward from the
// nearest checkpoint. Lines are separated by '\n'; a '\r' before it belongs to
// the line ending. A document with N newlines has N + 1 lines.
//
// The index can be filled incrementally (background indexing of huge files).
// While it is incomplete, lineCount() only counts lines whose end is known.
class WPLUS_CORE_EXPORT LineIndex
{
public:
    struct Checkpoint
    {
        qint64 line;   // line number
        qint64 offset; // byte offset where that line starts
    };

    static constexpr qint64 kDefaultInterval = 1024;

    explicit LineIndex(qint64 interval = kDefaultInterval);

    void reset();            // empty, complete index (an empty document has one line)
    void beginIncremental(); // empty index that will be filled by appendCheckpoints()
    // `scannedEnd`: the bytes before it have been scanned (line numbers are known up to there).
    void appendCheckpoints(const std::vector<Checkpoint> &checkpoints, qint64 newlineCount, bool complete,
                           qint64 scannedEnd = -1);

    // Scans `data` (which starts at document offset `baseOffset`). `newlines` is the
    // number of newlines before `data` and is updated. Checkpoints are appended to `out`.
    static void scan(const char *data, qint64 length, qint64 baseOffset, qint64 interval,
                     qint64 &newlines, std::vector<Checkpoint> &out);

    qint64 interval() const { return m_interval; }
    bool isComplete() const { return m_complete; }
    // While incomplete: offsets up to here have known line numbers.
    qint64 scannedEnd() const { return m_scannedEnd; }
    qint64 lineCount() const;
    qint64 newlineCount() const { return m_newlines; }
    size_t checkpointCount() const { return m_checkpoints.size(); }

    // Start offsets of up to `count` lines beginning at `firstLine`. While indexing,
    // the start of the first not yet complete line can be returned as well.
    std::vector<qint64> lineStarts(const PieceTable &text, qint64 firstLine, qint64 count) const;
    // -1 while indexing if `offset` lies beyond scannedEnd(): its line number is not known
    // yet, and counting it here would read the rest of a huge file on the calling thread.
    qint64 lineOf(const PieceTable &text, qint64 offset) const;

    // Keep the index in sync with edits. `positionLine` is the line containing `position`.
    void onInsert(qint64 position, qint64 positionLine, const QByteArray &bytes);
    void onRemove(qint64 position, qint64 length, qint64 removedNewlines);

private:
    std::vector<Checkpoint>::iterator firstCheckpointAfter(qint64 offset);

    qint64 m_interval;
    std::vector<Checkpoint> m_checkpoints;
    qint64 m_newlines = 0;
    bool m_complete = true;
    qint64 m_scannedEnd = 0;
};

} // namespace wplus
