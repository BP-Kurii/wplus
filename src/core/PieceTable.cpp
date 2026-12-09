#include "PieceTable.h"

#include <algorithm>

namespace wplus {

PieceTable::PieceTable(std::shared_ptr<FileSource> original, qint64 skip)
{
    resetToOriginal(std::move(original), skip);
}

PieceTable PieceTable::fromBytes(const QByteArray &bytes)
{
    PieceTable table;
    table.insert(0, {table.appendBytes(bytes)});
    return table;
}

void PieceTable::resetToOriginal(std::shared_ptr<FileSource> original, qint64 skip)
{
    m_original = std::move(original);
    m_pieces.clear();
    m_size = 0;
    if (m_original && m_original->size() > skip) {
        m_pieces.push_back({Piece::Source::Original, skip, m_original->size() - skip});
        m_size = m_original->size() - skip;
    }
}

void PieceTable::detachFromOriginal()
{
    m_pieces = materialized(m_pieces);
    m_original.reset();
}

void PieceTable::appendPieceBytes(QByteArray &target, const Piece &piece, qint64 offset, qint64 length) const
{
    if (piece.source == Piece::Source::Added)
        target.append(m_added.constData() + piece.start + offset, length);
    else if (m_original)
        target.append(m_original->read(piece.start + offset, length));
}

QByteArray PieceTable::read(qint64 position, qint64 length) const
{
    if (position < 0) {
        length += position;
        position = 0;
    }
    length = std::min(length, m_size - position);
    if (length <= 0)
        return {};

    QByteArray result;
    result.reserve(length);
    const qint64 end = position + length;
    qint64 pieceStart = 0;
    for (const Piece &piece : m_pieces) {
        const qint64 pieceEnd = pieceStart + piece.length;
        if (pieceEnd > position) {
            const qint64 from = std::max(position, pieceStart);
            const qint64 to = std::min(end, pieceEnd);
            appendPieceBytes(result, piece, from - pieceStart, to - from);
            if (to >= end)
                break;
        }
        pieceStart = pieceEnd;
    }
    return result;
}

Piece PieceTable::appendBytes(const QByteArray &bytes)
{
    const Piece piece{Piece::Source::Added, m_added.size(), bytes.size()};
    m_added.append(bytes);
    return piece;
}

size_t PieceTable::splitAt(qint64 position)
{
    qint64 pieceStart = 0;
    for (size_t i = 0; i < m_pieces.size(); ++i) {
        if (position == pieceStart)
            return i;
        const Piece piece = m_pieces[i];
        if (position < pieceStart + piece.length) {
            const qint64 head = position - pieceStart;
            m_pieces[i].length = head;
            m_pieces.insert(m_pieces.begin() + qsizetype(i) + 1,
                            Piece{piece.source, piece.start + head, piece.length - head});
            return i + 1;
        }
        pieceStart += piece.length;
    }
    return m_pieces.size();
}

void PieceTable::insert(qint64 position, const Pieces &pieces)
{
    Q_ASSERT(position >= 0 && position <= m_size);
    qint64 total = 0;
    for (const Piece &piece : pieces)
        total += piece.length;
    if (total == 0)
        return;

    const size_t at = splitAt(position);
    // Typing appends to the add buffer: extend the previous piece instead of adding one per key.
    if (pieces.size() == 1 && at > 0) {
        Piece &previous = m_pieces[at - 1];
        const Piece &piece = pieces.front();
        if (previous.source == piece.source && previous.start + previous.length == piece.start) {
            previous.length += piece.length;
            m_size += total;
            return;
        }
    }
    Pieces nonEmpty;
    nonEmpty.reserve(pieces.size());
    std::copy_if(pieces.begin(), pieces.end(), std::back_inserter(nonEmpty),
                 [](const Piece &piece) { return piece.length > 0; });
    m_pieces.insert(m_pieces.begin() + qsizetype(at), nonEmpty.begin(), nonEmpty.end());
    m_size += total;
}

Pieces PieceTable::remove(qint64 position, qint64 length)
{
    length = std::min(length, m_size - position);
    if (position < 0 || length <= 0)
        return {};
    const size_t first = splitAt(position);
    const size_t last = splitAt(position + length);
    Pieces removed(m_pieces.begin() + qsizetype(first), m_pieces.begin() + qsizetype(last));
    m_pieces.erase(m_pieces.begin() + qsizetype(first), m_pieces.begin() + qsizetype(last));
    m_size -= length;
    return removed;
}

QByteArray PieceTable::bytesOf(const Pieces &pieces) const
{
    QByteArray result;
    for (const Piece &piece : pieces)
        appendPieceBytes(result, piece, 0, piece.length);
    return result;
}

Pieces PieceTable::materialized(const Pieces &pieces)
{
    Pieces result;
    result.reserve(pieces.size());
    for (const Piece &piece : pieces) {
        if (piece.source == Piece::Source::Added) {
            result.push_back(piece);
            continue;
        }
        QByteArray bytes;
        appendPieceBytes(bytes, piece, 0, piece.length);
        result.push_back(appendBytes(bytes));
    }
    return result;
}

} // namespace wplus
