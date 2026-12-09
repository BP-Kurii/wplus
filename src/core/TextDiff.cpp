#include "TextDiff.h"

#include <QHash>

#include <algorithm>
#include <unordered_map>

namespace wplus {

namespace {

constexpr qint64 kChunk = 4 * 1024 * 1024;
// Myers costs O((N + M) * D). Where a region needs more edits than this, it is taken as
// one changed block instead of being aligned line by line.
constexpr qsizetype kMaxEditDistance = 2000;
constexpr qsizetype kMaxWork = 400'000'000;
// Regions larger than this look for unique lines as anchors first (patience diff).
constexpr qsizetype kAnchorThreshold = 64;

// ---------------------------------------------------------------- the edit script

struct Ops
{
    // One entry per step: 0 equal (a and b advance), 1 delete (a), 2 insert (b).
    std::vector<std::pair<quint8, qsizetype>> runs; // (op, length)
    void add(quint8 op, qsizetype count)
    {
        if (count <= 0)
            return;
        if (!runs.empty() && runs.back().first == op)
            runs.back().second += count;
        else
            runs.emplace_back(op, count);
    }
};

class Differ
{
public:
    Differ(const std::vector<quint64> &a, const std::vector<quint64> &b, std::stop_token stop)
        : m_a(a)
        , m_b(b)
        , m_stop(stop)
    {
    }

    void run(Ops &ops) { diff(0, qsizetype(m_a.size()), 0, qsizetype(m_b.size()), ops); }
    bool approximate() const { return m_approximate; }

private:
    void diff(qsizetype aLo, qsizetype aHi, qsizetype bLo, qsizetype bHi, Ops &ops)
    {
        // Common prefix and suffix.
        qsizetype prefix = 0;
        while (aLo + prefix < aHi && bLo + prefix < bHi && m_a[size_t(aLo + prefix)] == m_b[size_t(bLo + prefix)])
            ++prefix;
        ops.add(0, prefix);
        aLo += prefix;
        bLo += prefix;
        qsizetype suffix = 0;
        while (aHi - suffix > aLo && bHi - suffix > bLo && m_a[size_t(aHi - suffix - 1)] == m_b[size_t(bHi - suffix - 1)])
            ++suffix;
        aHi -= suffix;
        bHi -= suffix;

        if (aLo == aHi || bLo == bHi || m_stop.stop_requested()) {
            ops.add(1, aHi - aLo);
            ops.add(2, bHi - bLo);
        } else if ((aHi - aLo) + (bHi - bLo) > kAnchorThreshold && anchored(aLo, aHi, bLo, bHi, ops)) {
            // done by the anchors
        } else {
            myers(aLo, aHi, bLo, bHi, ops);
        }
        ops.add(0, suffix);
    }

    // Patience diff: lines that occur once on each side, in increasing order on both,
    // split the region. False if there are none.
    bool anchored(qsizetype aLo, qsizetype aHi, qsizetype bLo, qsizetype bHi, Ops &ops)
    {
        struct Count
        {
            qsizetype a = 0;
            qsizetype b = 0;
            qsizetype aIndex = -1;
            qsizetype bIndex = -1;
        };
        std::unordered_map<quint64, Count> counts;
        counts.reserve(size_t((aHi - aLo) + (bHi - bLo)));
        for (qsizetype i = aLo; i < aHi; ++i) {
            Count &c = counts[m_a[size_t(i)]];
            ++c.a;
            c.aIndex = i;
        }
        for (qsizetype j = bLo; j < bHi; ++j) {
            auto it = counts.find(m_b[size_t(j)]);
            if (it != counts.end()) {
                ++it->second.b;
                it->second.bIndex = j;
            }
        }
        std::vector<std::pair<qsizetype, qsizetype>> unique; // (a index, b index), by a index
        for (qsizetype i = aLo; i < aHi; ++i) {
            const Count &c = counts[m_a[size_t(i)]];
            if (c.a == 1 && c.b == 1)
                unique.emplace_back(i, c.bIndex);
        }
        if (unique.empty())
            return false;
        // The longest increasing run of b indices (patience sorting).
        std::vector<qsizetype> tails; // index into unique
        std::vector<qsizetype> previous(unique.size(), -1);
        for (qsizetype k = 0; k < qsizetype(unique.size()); ++k) {
            const auto pos = std::lower_bound(tails.begin(), tails.end(), unique[size_t(k)].second,
                                              [&](qsizetype t, qsizetype value) { return unique[size_t(t)].second < value; });
            if (pos != tails.begin())
                previous[size_t(k)] = *(pos - 1);
            if (pos == tails.end())
                tails.push_back(k);
            else
                *pos = k;
        }
        std::vector<std::pair<qsizetype, qsizetype>> anchors;
        for (qsizetype k = tails.back(); k >= 0; k = previous[size_t(k)])
            anchors.push_back(unique[size_t(k)]);
        std::reverse(anchors.begin(), anchors.end());

        qsizetype a = aLo;
        qsizetype b = bLo;
        for (const auto &[ai, bi] : anchors) {
            diff(a, ai, b, bi, ops);
            ops.add(0, 1);
            a = ai + 1;
            b = bi + 1;
        }
        diff(a, aHi, b, bHi, ops);
        return true;
    }

    struct Point
    {
        qsizetype x;
        qsizetype y;
    };

    // Myers' linear-space algorithm: find the middle snake, then solve both halves.
    void myers(qsizetype aLo, qsizetype aHi, qsizetype bLo, qsizetype bHi, Ops &ops)
    {
        std::vector<Point> path;
        if (!findPath(aLo, bLo, aHi, bHi, path)) {
            m_approximate = true; // too different: one changed block
            ops.add(1, aHi - aLo);
            ops.add(2, bHi - bLo);
            return;
        }
        // Walk the path: diagonals are equal lines, other steps a delete or an insert.
        for (size_t i = 0; i + 1 < path.size(); ++i) {
            Point from = path[i];
            const Point to = path[i + 1];
            walkDiagonal(from, to, ops);
            const qsizetype dx = to.x - from.x;
            const qsizetype dy = to.y - from.y;
            if (dx < dy) {
                ops.add(2, 1);
                ++from.y;
            } else if (dx > dy) {
                ops.add(1, 1);
                ++from.x;
            }
            walkDiagonal(from, to, ops);
        }
    }

    void walkDiagonal(Point &from, const Point &to, Ops &ops)
    {
        qsizetype run = 0;
        while (from.x < to.x && from.y < to.y && m_a[size_t(from.x)] == m_b[size_t(from.y)]) {
            ++from.x;
            ++from.y;
            ++run;
        }
        ops.add(0, run);
    }

    // Points of the path from (left, top) to (right, bottom); false if it costs too much.
    bool findPath(qsizetype left, qsizetype top, qsizetype right, qsizetype bottom, std::vector<Point> &path)
    {
        Point start{};
        Point finish{};
        const int found = midpoint(left, top, right, bottom, start, finish);
        if (found < 0)
            return false;
        if (found == 0) { // empty box
            if (path.empty() || path.back().x != left || path.back().y != top)
                path.push_back({left, top});
            return true;
        }
        std::vector<Point> head;
        if (!findPath(left, top, start.x, start.y, head))
            return false;
        if (head.empty())
            head.push_back(start);
        std::vector<Point> tail;
        if (!findPath(finish.x, finish.y, right, bottom, tail))
            return false;
        if (tail.empty())
            tail.push_back(finish);
        for (const Point &p : head)
            if (path.empty() || path.back().x != p.x || path.back().y != p.y)
                path.push_back(p);
        for (const Point &p : tail)
            if (path.empty() || path.back().x != p.x || path.back().y != p.y)
                path.push_back(p);
        return true;
    }

    // 1: found the middle snake, 0: the box is empty, -1: too many edits or stopped.
    int midpoint(qsizetype left, qsizetype top, qsizetype right, qsizetype bottom, Point &start, Point &finish)
    {
        const qsizetype width = right - left;
        const qsizetype height = bottom - top;
        const qsizetype size = width + height;
        if (size == 0)
            return 0;
        const qsizetype delta = width - height;
        const qsizetype max = (size + 1) / 2;
        // At most kMaxEditDistance edits, and less for huge regions (cost (N + M) * D).
        const qsizetype limit = std::min({max, kMaxEditDistance, std::max<qsizetype>(64, kMaxWork / size)});
        const qsizetype offset = limit + 1;
        std::vector<qsizetype> vf(size_t(2 * limit + 3), 0);
        std::vector<qsizetype> vb(size_t(2 * limit + 3), 0);
        vf[size_t(offset + 1)] = left;
        vb[size_t(offset + 1)] = bottom;
        const auto at = [offset](std::vector<qsizetype> &v, qsizetype k) -> qsizetype & { return v[size_t(k + offset)]; };

        for (qsizetype d = 0; d <= limit; ++d) {
            if ((d & 63) == 0 && m_stop.stop_requested())
                return -1;
            // Forward.
            for (qsizetype k = d; k >= -d; k -= 2) {
                const qsizetype c = k - delta;
                qsizetype x;
                qsizetype px;
                if (k == -d || (k != d && at(vf, k - 1) < at(vf, k + 1))) {
                    px = x = at(vf, k + 1);
                } else {
                    px = at(vf, k - 1);
                    x = px + 1;
                }
                qsizetype y = top + (x - left) - k;
                const qsizetype py = (d == 0 || x != px) ? y : y - 1;
                while (x < right && y < bottom && m_a[size_t(x)] == m_b[size_t(y)]) {
                    ++x;
                    ++y;
                }
                at(vf, k) = x;
                if ((delta & 1) != 0 && c >= -(d - 1) && c <= d - 1 && y >= at(vb, c)) {
                    start = {px, py};
                    finish = {x, y};
                    return 1;
                }
            }
            // Backward.
            for (qsizetype c = d; c >= -d; c -= 2) {
                const qsizetype k = c + delta;
                qsizetype y;
                qsizetype py;
                if (c == -d || (c != d && at(vb, c - 1) > at(vb, c + 1))) {
                    py = y = at(vb, c + 1);
                } else {
                    py = at(vb, c - 1);
                    y = py - 1;
                }
                qsizetype x = left + (y - top) + k;
                const qsizetype px = (d == 0 || y != py) ? x : x + 1;
                while (x > left && y > top && m_a[size_t(x - 1)] == m_b[size_t(y - 1)]) {
                    --x;
                    --y;
                }
                at(vb, c) = y;
                if ((delta & 1) == 0 && k >= -d && k <= d && x <= at(vf, k)) {
                    start = {x, y};
                    finish = {px, py};
                    return 1;
                }
            }
        }
        return -1; // more than kMaxEditDistance edits
    }

    const std::vector<quint64> &m_a;
    const std::vector<quint64> &m_b;
    std::stop_token m_stop;
    bool m_approximate = false;
};

// ---------------------------------------------------------------- lines

bool isSpace(char c)
{
    return c == ' ' || c == '\t';
}

quint64 lineHash(QByteArrayView line, const DiffOptions &options)
{
    if (options.ignoreLineEndings && line.endsWith('\r'))
        line.chop(1);
    if (options.whitespace == DiffOptions::Whitespace::Compare && !options.ignoreCase)
        return qHash(line, 0x9E3779B97F4A7C15ull);
    QByteArray normal;
    normal.reserve(line.size());
    bool pendingSpace = false;
    for (const char c : line) {
        if (isSpace(c)) {
            if (options.whitespace == DiffOptions::Whitespace::Compare)
                normal += c;
            else if (options.whitespace == DiffOptions::Whitespace::IgnoreChanges)
                pendingSpace = !normal.isEmpty();
            continue;
        }
        if (pendingSpace) {
            normal += ' ';
            pendingSpace = false;
        }
        normal += options.ignoreCase && c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    }
    return qHash(QByteArrayView(normal), 0x9E3779B97F4A7C15ull);
}

// Hashes of all lines; false if there are too many or the work was stopped.
bool hashLines(const std::function<QByteArray(qint64, qint64)> &read, qint64 size, const DiffOptions &options,
               std::stop_token stop, std::vector<quint64> &hashes, const std::function<void(qint64)> &progress)
{
    QByteArray pending; // a line that continues in the next chunk
    for (qint64 position = 0; position < size; position += kChunk) {
        if (stop.stop_requested())
            return false;
        const QByteArray chunk = read(position, std::min(kChunk, size - position));
        qsizetype begin = 0;
        for (qsizetype newline = chunk.indexOf('\n'); newline >= 0; newline = chunk.indexOf('\n', begin)) {
            if (pending.isEmpty()) {
                hashes.push_back(lineHash(QByteArrayView(chunk).sliced(begin, newline - begin), options));
            } else {
                pending += QByteArrayView(chunk).sliced(begin, newline - begin);
                hashes.push_back(lineHash(pending, options));
                pending.clear();
            }
            begin = newline + 1;
            if (qint64(hashes.size()) > TextDiff::kMaxLines)
                return false;
        }
        pending += QByteArrayView(chunk).sliced(begin);
        if (progress)
            progress(position + chunk.size());
    }
    hashes.push_back(lineHash(pending, options)); // the last line (empty after a final line break)
    return true;
}

DiffResult blocksFrom(const std::vector<TextDiff::Span> &spans, qint64 leftLines, qint64 rightLines)
{
    DiffResult result;
    result.leftLines = leftLines;
    result.rightLines = rightLines;
    for (const TextDiff::Span &span : spans) {
        DiffBlock block;
        block.leftLine = span.aStart;
        block.leftCount = span.aCount;
        block.rightLine = span.bStart;
        block.rightCount = span.bCount;
        block.kind = span.equal ? DiffBlock::Kind::Equal
                     : span.aCount && span.bCount ? DiffBlock::Kind::Changed
                     : span.aCount                ? DiffBlock::Kind::Deleted
                                                  : DiffBlock::Kind::Inserted;
        result.blocks.push_back(block);
    }
    result.complete = true;
    return result;
}

} // namespace

// ---------------------------------------------------------------- DiffResult

int DiffResult::differenceCount() const
{
    return int(std::count_if(blocks.begin(), blocks.end(), [](const DiffBlock &b) { return b.kind != DiffBlock::Kind::Equal; }));
}

int DiffResult::blockAt(qint64 line, bool left) const
{
    // Blocks are ordered on both sides; find the last one starting at or before `line`
    // that covers it (empty blocks on this side cover nothing).
    const auto first = std::upper_bound(blocks.begin(), blocks.end(), line, [left](qint64 value, const DiffBlock &b) {
        return value < (left ? b.leftLine : b.rightLine);
    });
    for (auto it = first; it != blocks.begin();) {
        --it;
        const qint64 start = left ? it->leftLine : it->rightLine;
        const qint64 count = left ? it->leftCount : it->rightCount;
        if (line >= start && line < start + count)
            return int(it - blocks.begin());
        if (count > 0)
            break;
    }
    return -1;
}

qint64 DiffResult::mapLine(qint64 line, bool fromLeft) const
{
    const int index = blockAt(line, fromLeft);
    if (index < 0)
        return fromLeft ? std::min(line, rightLines - 1) : std::min(line, leftLines - 1);
    const DiffBlock &b = blocks[size_t(index)];
    const qint64 offset = line - (fromLeft ? b.leftLine : b.rightLine);
    if (b.kind == DiffBlock::Kind::Equal)
        return (fromLeft ? b.rightLine : b.leftLine) + offset;
    const qint64 otherStart = fromLeft ? b.rightLine : b.leftLine;
    const qint64 otherCount = fromLeft ? b.rightCount : b.leftCount;
    return otherCount > 0 ? otherStart + std::min(offset, otherCount - 1) : otherStart;
}

// ---------------------------------------------------------------- TextDiff

namespace TextDiff {

std::vector<Span> diffSequences(const std::vector<quint64> &a, const std::vector<quint64> &b, bool *approximate,
                                std::stop_token stop)
{
    Ops ops;
    Differ differ(a, b, stop);
    differ.run(ops);
    if (approximate)
        *approximate = differ.approximate();
    // Runs of deletes and inserts next to each other become one span.
    std::vector<Span> spans;
    qsizetype x = 0;
    qsizetype y = 0;
    for (const auto &[op, count] : ops.runs) {
        if (op == 0) {
            spans.push_back({true, x, count, y, count});
            x += count;
            y += count;
            continue;
        }
        if (spans.empty() || spans.back().equal)
            spans.push_back({false, x, 0, y, 0});
        if (op == 1) {
            spans.back().aCount += count;
            x += count;
        } else {
            spans.back().bCount += count;
            y += count;
        }
    }
    return spans;
}

DiffResult compare(const PieceTable &left, const PieceTable &right, const DiffOptions &options, std::stop_token stop,
                   const std::function<void(int)> &progress)
{
    const qint64 total = std::max<qint64>(1, left.size() + right.size());
    std::vector<quint64> a;
    std::vector<quint64> b;
    const auto readLeft = [&left](qint64 offset, qint64 length) { return left.read(offset, length); };
    const auto readRight = [&right](qint64 offset, qint64 length) { return right.read(offset, length); };
    // Hashing is most of the work for big similar files: it reports 0-80 %.
    const auto report = [&](qint64 base) {
        return [&progress, base, total](qint64 done) {
            if (progress)
                progress(int(80 * (base + done) / total));
        };
    };
    DiffResult failed;
    if (!hashLines(readLeft, left.size(), options, stop, a, report(0))
        || !hashLines(readRight, right.size(), options, stop, b, report(left.size())))
        return failed;
    bool approximate = false;
    const std::vector<Span> spans = diffSequences(a, b, &approximate, stop);
    if (stop.stop_requested())
        return failed;
    DiffResult result = blocksFrom(spans, qint64(a.size()), qint64(b.size()));
    result.approximate = approximate;
    if (progress)
        progress(100);
    return result;
}

DiffResult compare(const QByteArray &left, const QByteArray &right, const DiffOptions &options)
{
    return compare(PieceTable::fromBytes(left), PieceTable::fromBytes(right), options);
}

LineDiff compareLine(QByteArrayView left, QByteArrayView right, const DiffOptions &options)
{
    LineDiff diff;
    if (options.ignoreLineEndings) {
        if (left.endsWith('\r'))
            left.chop(1);
        if (right.endsWith('\r'))
            right.chop(1);
    }
    if (left.size() > kMaxLineCompare || right.size() > kMaxLineCompare) {
        if (!left.isEmpty())
            diff.left.emplace_back(0, left.size());
        if (!right.isEmpty())
            diff.right.emplace_back(0, right.size());
        return diff;
    }
    // Tokens: words (letters, digits, _ and all non-ASCII bytes), runs of spaces, single
    // other characters.
    struct Token
    {
        qsizetype start;
        qsizetype end;
    };
    const auto tokenize = [&options](QByteArrayView text, std::vector<Token> &tokens, std::vector<quint64> &hashes) {
        const auto wordByte = [](char c) {
            const auto u = static_cast<unsigned char>(c);
            return u >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        };
        qsizetype i = 0;
        while (i < text.size()) {
            qsizetype j = i + 1;
            if (wordByte(text[i])) {
                while (j < text.size() && wordByte(text[j]))
                    ++j;
            } else if (isSpace(text[i])) {
                while (j < text.size() && isSpace(text[j]))
                    ++j;
            }
            const QByteArrayView piece = text.sliced(i, j - i);
            const bool space = isSpace(text[i]);
            if (!(space && options.whitespace == DiffOptions::Whitespace::IgnoreAll)) {
                tokens.push_back({i, j});
                if (space && options.whitespace == DiffOptions::Whitespace::IgnoreChanges)
                    hashes.push_back(qHash(QByteArrayView(" ")));
                else if (options.ignoreCase)
                    hashes.push_back(qHash(piece.toByteArray().toLower()));
                else
                    hashes.push_back(qHash(piece));
            }
            i = j;
        }
    };
    std::vector<Token> leftTokens;
    std::vector<Token> rightTokens;
    std::vector<quint64> leftHashes;
    std::vector<quint64> rightHashes;
    tokenize(left, leftTokens, leftHashes);
    tokenize(right, rightTokens, rightHashes);
    const auto add = [](std::vector<std::pair<qsizetype, qsizetype>> &ranges, qsizetype start, qsizetype end) {
        if (end <= start)
            return;
        if (!ranges.empty() && ranges.back().second >= start)
            ranges.back().second = std::max(ranges.back().second, end);
        else
            ranges.emplace_back(start, end);
    };
    for (const Span &span : diffSequences(leftHashes, rightHashes)) {
        if (span.equal)
            continue;
        if (span.aCount > 0)
            add(diff.left, leftTokens[size_t(span.aStart)].start, leftTokens[size_t(span.aStart + span.aCount - 1)].end);
        if (span.bCount > 0)
            add(diff.right, rightTokens[size_t(span.bStart)].start, rightTokens[size_t(span.bStart + span.bCount - 1)].end);
    }
    return diff;
}

} // namespace TextDiff

} // namespace wplus
