#pragma once

#include "core/wplus_core_export.h"

#include "PieceTable.h"

#include <QByteArray>

#include <functional>
#include <stop_token>
#include <utility>
#include <vector>

namespace wplus {

// What counts as equal when comparing.
struct DiffOptions
{
    enum class Whitespace {
        Compare,       // every space counts
        IgnoreChanges, // runs of spaces/tabs count as one space; leading and trailing ones are ignored
        IgnoreAll,     // spaces and tabs are ignored completely
    };
    Whitespace whitespace = Whitespace::Compare;
    bool ignoreCase = false;       // ASCII letters
    bool ignoreLineEndings = true; // "a\r\n" equals "a\n"

    bool operator==(const DiffOptions &) const = default;
};

// A run of lines: equal on both sides, or a difference.
struct DiffBlock
{
    enum class Kind {
        Equal,
        Changed,  // lines on both sides differ
        Deleted,  // lines only on the left
        Inserted, // lines only on the right
    };
    Kind kind = Kind::Equal;
    qint64 leftLine = 0;
    qint64 leftCount = 0;
    qint64 rightLine = 0;
    qint64 rightCount = 0;

    bool operator==(const DiffBlock &) const = default;
};

// The line differences of two texts. Lines are counted like Document::lineCount():
// "a\nb\n" has three lines, the last one empty.
struct WPLUS_CORE_EXPORT DiffResult
{
    std::vector<DiffBlock> blocks; // in order, covering both texts completely
    qint64 leftLines = 0;
    qint64 rightLines = 0;
    bool complete = false; // false: cancelled, or a side was too large
    bool approximate = false; // a part was too different to align line by line; it is one changed block

    // Blocks that are not Equal.
    int differenceCount() const;
    bool identical() const { return complete && differenceCount() == 0; }
    // The block that holds `line` of a side (-1: none).
    int blockAt(qint64 line, bool left) const;
    // The line on the other side that corresponds to `line`: the same line within equal
    // blocks, else the first line of the block (or where it would be).
    qint64 mapLine(qint64 line, bool fromLeft) const;
};

namespace TextDiff {

// Ranges of bytes [start, end) that differ inside one pair of changed lines.
struct LineDiff
{
    std::vector<std::pair<qsizetype, qsizetype>> left;
    std::vector<std::pair<qsizetype, qsizetype>> right;
};

// Compares two texts line by line. Use snapshots (Document::snapshot()) to compare on a
// worker thread. Lines are hashed, so memory is about 8 bytes per line; at most
// kMaxLines lines per side. `progress` gets a value from 0 to 100.
WPLUS_CORE_EXPORT DiffResult compare(const PieceTable &left, const PieceTable &right, const DiffOptions &options = {},
                                     std::stop_token stop = {}, const std::function<void(int percent)> &progress = {});
// The same for byte arrays (small texts, tests).
WPLUS_CORE_EXPORT DiffResult compare(const QByteArray &left, const QByteArray &right, const DiffOptions &options = {});

// The differing parts of two lines, by words (letters and digits), runs of spaces and
// single other characters, so a changed word is marked as a whole. Line endings are not
// part of the lines. Very long lines are compared as a whole.
WPLUS_CORE_EXPORT LineDiff compareLine(QByteArrayView left, QByteArrayView right, const DiffOptions &options = {});

// Edit script of two sequences of hashes (for tests): runs of (equal, a-count, b-count).
struct Span
{
    bool equal = false;
    qsizetype aStart = 0;
    qsizetype aCount = 0;
    qsizetype bStart = 0;
    qsizetype bCount = 0;
};
WPLUS_CORE_EXPORT std::vector<Span> diffSequences(const std::vector<quint64> &a, const std::vector<quint64> &b,
                                                  bool *approximate = nullptr, std::stop_token stop = {});

constexpr qint64 kMaxLines = 20'000'000;
constexpr qsizetype kMaxLineCompare = 64 * 1024; // longer lines are not split into words

} // namespace TextDiff

} // namespace wplus
