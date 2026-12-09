#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>

#include <functional>
#include <stop_token>
#include <vector>

namespace wplus {

// Binary comparison byte by byte: two files at the same offsets, or aligned, so bytes
// inserted or removed on one side do not make the rest of the file a difference.

struct ByteDiffBlock
{
    enum class Kind {
        Equal,
        Changed,  // bytes on both sides differ
        Deleted,  // bytes only on the left
        Inserted, // bytes only on the right
    };
    Kind kind = Kind::Equal;
    qint64 leftStart = 0;
    qint64 leftLength = 0;
    qint64 rightStart = 0;
    qint64 rightLength = 0;
    // Deleted/Inserted: the block on the other side with the same bytes (a moved block), -1: none.
    int movedTo = -1;

    bool operator==(const ByteDiffBlock &) const = default;
};

struct WPLUS_CORE_EXPORT ByteDiffResult
{
    std::vector<ByteDiffBlock> blocks; // in order, covering both files completely
    qint64 leftSize = 0;
    qint64 rightSize = 0;
    bool aligned = false;     // inserted and removed bytes were looked for
    bool complete = false;    // false: cancelled
    bool approximate = false; // a part was too different to align byte by byte, or too many differences

    int differenceCount() const;
    bool identical() const { return complete && differenceCount() == 0; }
    // Bytes that differ: the longer side of each difference.
    qint64 differentBytes() const;
    // The block that holds byte `offset` of a side (the last block at the end), -1: none.
    int blockAt(qint64 offset, bool left) const;
    // The byte on the other side that corresponds to `offset`: the same byte in equal blocks and
    // changes of the same length, else the start of the block on the other side.
    qint64 mapOffset(qint64 offset, bool fromLeft) const;
};

struct ByteDiffOptions
{
    bool align = true; // look for inserted and removed bytes (else: the same offsets)
    int maxDifferences = 1'000'000; // past it the rest is one changed block (approximate)
};

namespace ByteDiff {

using Reader = std::function<QByteArray(qint64 offset, qint64 length)>;

// Compares two files given by readers (snapshots of documents on a worker thread). Prefix and
// suffix are skipped first; the rest is cut into content-defined chunks whose hashes are
// aligned, then the differing chunks byte by byte. Moved blocks (the same bytes deleted at one
// place and inserted at another) are paired through `movedTo`.
WPLUS_CORE_EXPORT ByteDiffResult compare(const Reader &left, qint64 leftSize, const Reader &right, qint64 rightSize,
                                         const ByteDiffOptions &options = {}, std::stop_token stop = {});
// The same for byte arrays (tests).
WPLUS_CORE_EXPORT ByteDiffResult compare(const QByteArray &left, const QByteArray &right, const ByteDiffOptions &options = {});

constexpr qint64 kByteLevel = 64 * 1024;  // regions up to this size are aligned byte by byte
constexpr qint64 kMinMoved = 16;          // shorter blocks are not paired as moved

} // namespace ByteDiff

} // namespace wplus
