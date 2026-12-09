#include "DiffDecorations.h"

#include <algorithm>

namespace wplus {

DiffDecorations::DiffDecorations(std::shared_ptr<const DiffResult> result, bool left, DiffOptions options,
                                 std::function<QByteArray(qint64)> otherLine)
    : m_result(std::move(result))
    , m_left(left)
    , m_options(options)
    , m_otherLine(std::move(otherLine))
{
    // Where the other side has more lines in a block, this side gets filler rows after
    // its own lines of the block.
    const qint64 lines = left ? m_result->leftLines : m_result->rightLines;
    m_lines = lines;
    for (const DiffBlock &block : m_result->blocks) {
        if (block.kind == DiffBlock::Kind::Equal)
            continue;
        const qint64 own = left ? block.leftCount : block.rightCount;
        const qint64 other = left ? block.rightCount : block.leftCount;
        if (other <= own)
            continue;
        const qint64 after = (left ? block.leftLine : block.rightLine) + own;
        const int rows = int(other - own);
        if (after >= lines)
            m_gapAtEnd += rows;
        else
            m_gaps[after] += rows;
    }
    for (auto it = m_gaps.cbegin(); it != m_gaps.cend(); ++it)
        m_gapLines.push_back(it.key());
    std::sort(m_gapLines.begin(), m_gapLines.end());
    qint64 sum = 0;
    for (const qint64 line : m_gapLines) {
        m_gapPrefix.push_back(sum);
        sum += m_gaps.value(line);
    }
}

qint64 DiffDecorations::rowsBefore(qint64 line) const
{
    // Filler rows of lines before `line`.
    const auto it = std::lower_bound(m_gapLines.begin(), m_gapLines.end(), line);
    const size_t index = size_t(it - m_gapLines.begin());
    const qint64 filler = index == 0 ? 0 : m_gapPrefix[index - 1] + m_gaps.value(m_gapLines[index - 1]);
    return line + filler;
}

std::pair<qint64, qint64> DiffDecorations::lineAtRow(qint64 row) const
{
    // The last line whose rows start at or before `row` (rowsBefore grows with the line).
    qint64 low = 0;
    qint64 high = std::max<qint64>(0, m_lines - 1);
    while (low < high) {
        const qint64 middle = (low + high + 1) / 2;
        if (rowsBefore(middle) <= row)
            low = middle;
        else
            high = middle - 1;
    }
    return {low, std::max<qint64>(0, row - rowsBefore(low))};
}

DiffDecorations::LineState DiffDecorations::stateOf(qint64 line) const
{
    const int index = m_result->blockAt(line, m_left);
    if (index < 0)
        return LineState::Equal;
    switch (m_result->blocks[size_t(index)].kind) {
    case DiffBlock::Kind::Equal:
        return LineState::Equal;
    case DiffBlock::Kind::Changed:
        return LineState::Changed;
    case DiffBlock::Kind::Deleted:
    case DiffBlock::Kind::Inserted:
        return LineState::Only;
    }
    return LineState::Equal;
}

std::vector<std::pair<qsizetype, qsizetype>> DiffDecorations::changedWords(qint64 line, QByteArrayView bytes) const
{
    if (const auto it = m_words.constFind(line); it != m_words.cend())
        return *it;
    std::vector<std::pair<qsizetype, qsizetype>> words;
    const int index = m_result->blockAt(line, m_left);
    if (index >= 0 && m_result->blocks[size_t(index)].kind == DiffBlock::Kind::Changed) {
        const DiffBlock &block = m_result->blocks[size_t(index)];
        // The k-th line of the block is compared with the k-th line on the other side.
        const qint64 k = line - (m_left ? block.leftLine : block.rightLine);
        const qint64 otherCount = m_left ? block.rightCount : block.leftCount;
        if (k < otherCount && m_otherLine) {
            const QByteArray other = m_otherLine((m_left ? block.rightLine : block.leftLine) + k);
            const TextDiff::LineDiff diff = m_left ? TextDiff::compareLine(bytes, other, m_options)
                                                   : TextDiff::compareLine(other, bytes, m_options);
            words = m_left ? diff.left : diff.right;
        } else if (!bytes.isEmpty()) {
            words.emplace_back(0, bytes.size()); // no counterpart: the whole line
        }
    }
    if (m_words.size() > 2000)
        m_words.clear();
    m_words.insert(line, words);
    return words;
}

} // namespace wplus
