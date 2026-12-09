#pragma once

#include "core/wplus_core_export.h"

#include "FileSource.h"

#include <QByteArray>

#include <memory>
#include <vector>

namespace wplus {

struct Piece
{
    enum class Source : quint8 { Original, Added };
    Source source = Source::Added;
    qint64 start = 0;
    qint64 length = 0;
};
using Pieces = std::vector<Piece>;

// Byte-exact text storage: the original file stays untouched and is
// read on demand. Inserted bytes go into an append-only buffer. The document
// is the sequence of pieces pointing into one of those two sources.
class WPLUS_CORE_EXPORT PieceTable
{
public:
    PieceTable() = default;
    // The whole file, or the file without its first `skip` bytes (a byte order mark).
    explicit PieceTable(std::shared_ptr<FileSource> original, qint64 skip = 0);
    // Text that only exists in memory (e.g. a UTF-16 file converted to UTF-8).
    static PieceTable fromBytes(const QByteArray &bytes);

    qint64 size() const { return m_size; }
    QByteArray read(qint64 position, qint64 length) const;

    // Stores bytes in the add buffer and returns the piece that refers to them.
    Piece appendBytes(const QByteArray &bytes);
    void insert(qint64 position, const Pieces &pieces);
    // Removes a range and returns its pieces, so it can be re-inserted (undo).
    Pieces remove(qint64 position, qint64 length);

    QByteArray bytesOf(const Pieces &pieces) const;
    // Copies the parts of `pieces` that refer to the original file into the add buffer.
    Pieces materialized(const Pieces &pieces);

    // Makes `original` (without its first `skip` bytes) the whole content, e.g. after saving.
    // The add buffer is kept.
    void resetToOriginal(std::shared_ptr<FileSource> original, qint64 skip = 0);
    // Copies everything that refers to the original file into the add buffer and drops the file.
    void detachFromOriginal();
    const std::shared_ptr<FileSource> &original() const { return m_original; }
    const Pieces &pieces() const { return m_pieces; }

private:
    void appendPieceBytes(QByteArray &target, const Piece &piece, qint64 offset, qint64 length) const;
    size_t splitAt(qint64 position);

    std::shared_ptr<FileSource> m_original;
    QByteArray m_added;
    Pieces m_pieces;
    qint64 m_size = 0;
};

} // namespace wplus
