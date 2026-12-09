#include "LineIndex.h"

#include <algorithm>
#include <cstring>

namespace wplus {

namespace {
constexpr qint64 kScanChunk = 64 * 1024;
}

LineIndex::LineIndex(qint64 interval)
    : m_interval(std::max<qint64>(interval, 1))
{
    reset();
}

void LineIndex::reset()
{
    m_checkpoints.assign(1, Checkpoint{0, 0});
    m_newlines = 0;
    m_complete = true;
    m_scannedEnd = 0;
}

void LineIndex::beginIncremental()
{
    reset();
    m_complete = false;
}

void LineIndex::appendCheckpoints(const std::vector<Checkpoint> &checkpoints, qint64 newlineCount, bool complete,
                                  qint64 scannedEnd)
{
    m_checkpoints.insert(m_checkpoints.end(), checkpoints.begin(), checkpoints.end());
    m_newlines = newlineCount;
    m_complete = complete;
    m_scannedEnd = std::max(m_scannedEnd, scannedEnd);
}

void LineIndex::scan(const char *data, qint64 length, qint64 baseOffset, qint64 interval,
                     qint64 &newlines, std::vector<Checkpoint> &out)
{
    const char *p = data;
    const char *end = data + length;
    while (p < end) {
        const char *newline = static_cast<const char *>(std::memchr(p, '\n', size_t(end - p)));
        if (!newline)
            break;
        ++newlines;
        if (newlines % interval == 0)
            out.push_back({newlines, baseOffset + (newline - data) + 1});
        p = newline + 1;
    }
}

qint64 LineIndex::lineCount() const
{
    return m_complete ? m_newlines + 1 : std::max<qint64>(m_newlines, 1);
}

std::vector<qint64> LineIndex::lineStarts(const PieceTable &text, qint64 firstLine, qint64 count) const
{
    std::vector<qint64> starts;
    if (firstLine < 0 || count <= 0 || firstLine > m_newlines)
        return starts;
    count = std::min(count, m_newlines - firstLine + 1);
    starts.reserve(size_t(count));

    auto checkpoint = std::upper_bound(m_checkpoints.begin(), m_checkpoints.end(), firstLine,
                                       [](qint64 line, const Checkpoint &c) { return line < c.line; });
    --checkpoint;
    qint64 line = checkpoint->line;
    qint64 position = checkpoint->offset;
    if (line == firstLine)
        starts.push_back(position);

    const qint64 end = text.size();
    while (qint64(starts.size()) < count && position < end) {
        const QByteArray chunk = text.read(position, kScanChunk);
        if (chunk.isEmpty())
            break;
        const char *data = chunk.constData();
        const char *chunkEnd = data + chunk.size();
        const char *p = data;
        while (p < chunkEnd && qint64(starts.size()) < count) {
            const char *newline = static_cast<const char *>(std::memchr(p, '\n', size_t(chunkEnd - p)));
            if (!newline)
                break;
            ++line;
            if (line >= firstLine)
                starts.push_back(position + (newline - data) + 1);
            p = newline + 1;
        }
        position += chunk.size();
    }
    return starts;
}

qint64 LineIndex::lineOf(const PieceTable &text, qint64 offset) const
{
    offset = std::clamp<qint64>(offset, 0, text.size());
    if (!m_complete && offset > m_scannedEnd)
        return -1;
    auto checkpoint = std::upper_bound(m_checkpoints.begin(), m_checkpoints.end(), offset,
                                       [](qint64 value, const Checkpoint &c) { return value < c.offset; });
    --checkpoint;
    qint64 line = checkpoint->line;
    qint64 position = checkpoint->offset;
    while (position < offset) {
        const QByteArray chunk = text.read(position, std::min(kScanChunk, offset - position));
        if (chunk.isEmpty())
            break;
        line += std::count(chunk.cbegin(), chunk.cend(), '\n');
        position += chunk.size();
    }
    return line;
}

std::vector<LineIndex::Checkpoint>::iterator LineIndex::firstCheckpointAfter(qint64 offset)
{
    return std::upper_bound(m_checkpoints.begin(), m_checkpoints.end(), offset,
                            [](qint64 value, const Checkpoint &c) { return value < c.offset; });
}

void LineIndex::onInsert(qint64 position, qint64 positionLine, const QByteArray &bytes)
{
    const qint64 length = bytes.size();
    if (length == 0)
        return;

    // Checkpoints inside the inserted text keep huge pastes fast to navigate.
    qint64 newlines = positionLine;
    std::vector<Checkpoint> inserted;
    scan(bytes.constData(), length, position, m_interval, newlines, inserted);
    const qint64 addedNewlines = newlines - positionLine;

    const auto after = firstCheckpointAfter(position);
    for (auto it = after; it != m_checkpoints.end(); ++it) {
        it->offset += length;
        it->line += addedNewlines;
    }
    m_checkpoints.insert(after, inserted.begin(), inserted.end());
    m_newlines += addedNewlines;
}

void LineIndex::onRemove(qint64 position, qint64 length, qint64 removedNewlines)
{
    if (length <= 0)
        return;
    // Line starts inside (position, position + length] disappear. The one at
    // `position` stays valid because the byte before it is unchanged.
    auto it = m_checkpoints.erase(firstCheckpointAfter(position), firstCheckpointAfter(position + length));
    for (; it != m_checkpoints.end(); ++it) {
        it->offset -= length;
        it->line -= removedNewlines;
    }
    m_newlines -= removedNewlines;
}

} // namespace wplus
