#include "ByteDiff.h"

#include "TextDiff.h"

#include <QHash>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace wplus {

using Kind = ByteDiffBlock::Kind;

int ByteDiffResult::differenceCount() const
{
    return int(std::count_if(blocks.begin(), blocks.end(), [](const ByteDiffBlock &b) { return b.kind != Kind::Equal; }));
}

qint64 ByteDiffResult::differentBytes() const
{
    qint64 total = 0;
    for (const ByteDiffBlock &b : blocks)
        if (b.kind != Kind::Equal)
            total += std::max(b.leftLength, b.rightLength);
    return total;
}

int ByteDiffResult::blockAt(qint64 offset, bool left) const
{
    if (blocks.empty() || offset < 0)
        return -1;
    // Blocks are in order on both sides: the first one that ends after `offset` holds it (blocks
    // empty on this side end where they start, so they are passed over).
    const auto it = std::partition_point(blocks.begin(), blocks.end(), [offset, left](const ByteDiffBlock &b) {
        return (left ? b.leftStart + b.leftLength : b.rightStart + b.rightLength) <= offset;
    });
    if (it == blocks.end())
        return int(blocks.size()) - 1;
    return int(it - blocks.begin());
}

qint64 ByteDiffResult::mapOffset(qint64 offset, bool fromLeft) const
{
    const int index = blockAt(offset, fromLeft);
    if (index < 0)
        return offset;
    const ByteDiffBlock &b = blocks[size_t(index)];
    const qint64 start = fromLeft ? b.leftStart : b.rightStart;
    const qint64 length = fromLeft ? b.leftLength : b.rightLength;
    const qint64 otherStart = fromLeft ? b.rightStart : b.leftStart;
    const qint64 otherLength = fromLeft ? b.rightLength : b.leftLength;
    const qint64 into = std::clamp<qint64>(offset - start, 0, std::max<qint64>(0, length));
    if (b.kind == Kind::Equal || (b.kind == Kind::Changed && length == otherLength) || offset >= start + length)
        return otherStart + std::min(into, otherLength);
    return otherStart + std::min(into, std::max<qint64>(0, otherLength - 1));
}

namespace ByteDiff {

namespace {

constexpr qint64 kPiece = 1 << 20;
constexpr qint64 kMaxChunks = 2'000'000;  // per side; the average chunk grows with the file
constexpr qint64 kShortEqual = 4;          // equal runs shorter than this between differences join them
constexpr qint64 kMaxMovedBytes = 16 << 20; // larger blocks are not compared for moves
constexpr qint64 kMovedBudget = 256 << 20;  // bytes read at most to find moved blocks

struct Cancelled
{
};

class Builder
{
public:
    explicit Builder(int maxDifferences)
        : m_max(maxDifferences)
    {
    }

    void add(bool equal, qint64 a, qint64 aLength, qint64 b, qint64 bLength)
    {
        if (aLength <= 0 && bLength <= 0)
            return;
        if (!blocks.empty()) {
            ByteDiffBlock &last = blocks.back();
            if ((last.kind == Kind::Equal) == equal) {
                last.leftLength += aLength;
                last.rightLength += bLength;
                if (!equal)
                    last.kind = kindOf(last.leftLength, last.rightLength);
                return;
            }
        }
        ByteDiffBlock block;
        block.kind = equal ? Kind::Equal : kindOf(aLength, bLength);
        block.leftStart = a;
        block.leftLength = aLength;
        block.rightStart = b;
        block.rightLength = bLength;
        blocks.push_back(block);
        if (!equal)
            ++m_differences;
    }

    bool full() const { return m_differences >= m_max; }

    // Equal runs of a few bytes between two differences belong to them (random data has many).
    std::vector<ByteDiffBlock> finish()
    {
        std::vector<ByteDiffBlock> out;
        out.reserve(blocks.size());
        for (size_t k = 0; k < blocks.size(); ++k) {
            const ByteDiffBlock &b = blocks[k];
            const bool shortGap = b.kind == Kind::Equal && b.leftLength < kShortEqual && !out.empty()
                                  && out.back().kind != Kind::Equal && k + 1 < blocks.size();
            if (shortGap || (b.kind != Kind::Equal && !out.empty() && out.back().kind != Kind::Equal)) {
                ByteDiffBlock &last = out.back();
                last.leftLength = b.leftStart + b.leftLength - last.leftStart;
                last.rightLength = b.rightStart + b.rightLength - last.rightStart;
                last.kind = kindOf(last.leftLength, last.rightLength);
                continue;
            }
            out.push_back(b);
        }
        return out;
    }

    std::vector<ByteDiffBlock> blocks;

private:
    static Kind kindOf(qint64 a, qint64 b) { return a > 0 && b > 0 ? Kind::Changed : a > 0 ? Kind::Deleted : Kind::Inserted; }

    int m_max;
    int m_differences = 0;
};

class Comparer
{
public:
    Comparer(const Reader &left, qint64 leftSize, const Reader &right, qint64 rightSize, const ByteDiffOptions &options,
             std::stop_token stop)
        : m_left(left)
        , m_right(right)
        , m_leftSize(leftSize)
        , m_rightSize(rightSize)
        , m_stop(stop)
        , m_builder(std::max(1, options.maxDifferences))
    {
    }

    ByteDiffResult sameOffsets()
    {
        const qint64 common = std::min(m_leftSize, m_rightSize);
        qint64 pos = 0;
        while (pos < common) {
            check();
            if (m_builder.full()) {
                m_builder.add(false, pos, common - pos, pos, common - pos);
                m_approximate = true;
                break;
            }
            const qint64 n = std::min(kPiece, common - pos);
            const QByteArray a = m_left(pos, n);
            const QByteArray b = m_right(pos, n);
            if (a.size() != n || b.size() != n)
                break;
            if (std::memcmp(a.constData(), b.constData(), size_t(n)) == 0) {
                m_builder.add(true, pos, n, pos, n);
            } else {
                qint64 i = 0;
                while (i < n) {
                    if (m_builder.full()) {
                        m_builder.add(false, pos + i, common - pos - i, pos + i, common - pos - i);
                        m_approximate = true;
                        addTail(common);
                        return result(false);
                    }
                    const bool equal = a[i] == b[i];
                    qint64 j = i + 1;
                    while (j < n && (a[j] == b[j]) == equal)
                        ++j;
                    m_builder.add(equal, pos + i, j - i, pos + i, j - i);
                    i = j;
                }
            }
            pos += n;
        }
        addTail(common);
        return result(false);
    }

    ByteDiffResult aligned()
    {
        const qint64 common = std::min(m_leftSize, m_rightSize);
        const qint64 prefix = commonPrefix(0, 0, common);
        const qint64 suffix = commonSuffix(m_leftSize, m_rightSize, common - prefix);
        m_builder.add(true, 0, prefix, 0, prefix);
        alignRegion(prefix, m_leftSize - suffix, prefix, m_rightSize - suffix);
        m_builder.add(true, m_leftSize - suffix, suffix, m_rightSize - suffix, suffix);
        return result(true);
    }

private:
    void check() const
    {
        if (m_stop.stop_requested())
            throw Cancelled{};
    }

    void addTail(qint64 common)
    {
        if (m_leftSize > common)
            m_builder.add(false, common, m_leftSize - common, m_rightSize, 0);
        else if (m_rightSize > common)
            m_builder.add(false, m_leftSize, 0, common, m_rightSize - common);
    }

    // Equal bytes from a and b onwards, at most `limit`.
    qint64 commonPrefix(qint64 a, qint64 b, qint64 limit) const
    {
        qint64 done = 0;
        while (done < limit) {
            check();
            const qint64 n = std::min(kPiece, limit - done);
            const QByteArray x = m_left(a + done, n);
            const QByteArray y = m_right(b + done, n);
            const qint64 m = std::min<qint64>(x.size(), y.size());
            if (m > 0 && std::memcmp(x.constData(), y.constData(), size_t(m)) == 0) {
                if (m < n)
                    return done + m;
                done += n;
                continue;
            }
            qint64 i = 0;
            while (i < m && x[i] == y[i])
                ++i;
            return done + i;
        }
        return done;
    }

    // Equal bytes before aEnd and bEnd, at most `limit`.
    qint64 commonSuffix(qint64 aEnd, qint64 bEnd, qint64 limit) const
    {
        qint64 done = 0;
        while (done < limit) {
            check();
            const qint64 n = std::min(kPiece, limit - done);
            const QByteArray x = m_left(aEnd - done - n, n);
            const QByteArray y = m_right(bEnd - done - n, n);
            if (x.size() != n || y.size() != n)
                return done;
            if (std::memcmp(x.constData(), y.constData(), size_t(n)) == 0) {
                done += n;
                continue;
            }
            qint64 i = 0;
            while (i < n && x[n - 1 - i] == y[n - 1 - i])
                ++i;
            return done + i;
        }
        return done;
    }

    void alignRegion(qint64 a0, qint64 a1, qint64 b0, qint64 b1)
    {
        check();
        const qint64 aLength = a1 - a0;
        const qint64 bLength = b1 - b0;
        if (aLength <= 0 || bLength <= 0 || m_builder.full()) {
            if (aLength > 0 && bLength > 0)
                m_approximate = true;
            m_builder.add(false, a0, aLength, b0, bLength);
            return;
        }
        if (aLength <= kByteLevel && bLength <= kByteLevel) {
            byteLevel(a0, m_left(a0, aLength), b0, m_right(b0, bLength));
            return;
        }
        // Content-defined chunks: an insertion changes only the chunks around it, the others
        // keep their hashes and are aligned like lines.
        qint64 average = 64;
        while (std::max(aLength, bLength) / average > kMaxChunks)
            average *= 2;
        std::vector<qint64> aStarts;
        std::vector<qint64> bStarts;
        std::vector<quint64> aHashes;
        std::vector<quint64> bHashes;
        chunk(m_left, a0, a1, average, aStarts, aHashes);
        chunk(m_right, b0, b1, average, bStarts, bHashes);
        bool approximate = false;
        const std::vector<TextDiff::Span> spans = TextDiff::diffSequences(aHashes, bHashes, &approximate, m_stop);
        check();
        m_approximate = m_approximate || approximate;
        for (const TextDiff::Span &span : spans) {
            const qint64 x0 = aStarts[size_t(span.aStart)];
            const qint64 x1 = aStarts[size_t(span.aStart + span.aCount)];
            const qint64 y0 = bStarts[size_t(span.bStart)];
            const qint64 y1 = bStarts[size_t(span.bStart + span.bCount)];
            if (span.equal) {
                m_builder.add(true, x0, x1 - x0, y0, y1 - y0);
                continue;
            }
            refine(x0, x1, y0, y1);
        }
    }

    // A differing region found by the chunks: its equal start and end, the rest byte by byte
    // if it is small enough.
    void refine(qint64 a0, qint64 a1, qint64 b0, qint64 b1)
    {
        if (m_builder.full() || a1 == a0 || b1 == b0) {
            alignRegion(a0, a1, b0, b1);
            return;
        }
        const qint64 prefix = commonPrefix(a0, b0, std::min(a1 - a0, b1 - b0));
        const qint64 suffix = commonSuffix(a1, b1, std::min(a1 - a0, b1 - b0) - prefix);
        m_builder.add(true, a0, prefix, b0, prefix);
        const qint64 x0 = a0 + prefix;
        const qint64 x1 = a1 - suffix;
        const qint64 y0 = b0 + prefix;
        const qint64 y1 = b1 - suffix;
        if (x1 - x0 <= kByteLevel && y1 - y0 <= kByteLevel && x1 > x0 && y1 > y0) {
            byteLevel(x0, m_left(x0, x1 - x0), y0, m_right(y0, y1 - y0));
        } else {
            if (x1 > x0 && y1 > y0)
                m_approximate = true;
            m_builder.add(false, x0, x1 - x0, y0, y1 - y0);
        }
        m_builder.add(true, x1, suffix, y1, suffix);
    }

    void byteLevel(qint64 a0, const QByteArray &a, qint64 b0, const QByteArray &b)
    {
        std::vector<quint64> x(size_t(a.size()));
        std::vector<quint64> y(size_t(b.size()));
        for (qsizetype i = 0; i < a.size(); ++i)
            x[size_t(i)] = quint8(a[i]);
        for (qsizetype i = 0; i < b.size(); ++i)
            y[size_t(i)] = quint8(b[i]);
        bool approximate = false;
        const std::vector<TextDiff::Span> spans = TextDiff::diffSequences(x, y, &approximate, m_stop);
        check();
        m_approximate = m_approximate || approximate;
        for (const TextDiff::Span &span : spans)
            m_builder.add(span.equal, a0 + span.aStart, span.aCount, b0 + span.bStart, span.bCount);
    }

    // Gear hashing (as in FastCDC): a chunk ends where the rolling hash has its low bits zero,
    // between a quarter and four times the average size.
    void chunk(const Reader &read, qint64 from, qint64 to, qint64 average, std::vector<qint64> &starts,
               std::vector<quint64> &hashes) const
    {
        static const std::array<quint64, 256> gear = [] {
            std::array<quint64, 256> table{};
            quint64 state = 0x9E3779B97F4A7C15ull;
            for (quint64 &value : table) { // splitmix64: the same table on every run
                state += 0x9E3779B97F4A7C15ull;
                quint64 z = state;
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
                value = z ^ (z >> 31);
            }
            return table;
        }();
        const quint64 mask = quint64(average - 1) << 16; // higher bits mix better
        const qint64 minimum = std::max<qint64>(16, average / 4);
        const qint64 maximum = average * 4;
        starts.clear();
        hashes.clear();
        starts.reserve(size_t((to - from) / average + 2));
        hashes.reserve(size_t((to - from) / average + 1));
        qint64 chunkStart = from;
        quint64 rolling = 0;
        quint64 hash = 0xCBF29CE484222325ull; // FNV-1a of the chunk's bytes
        starts.push_back(from);
        for (qint64 pos = from; pos < to;) {
            check();
            const QByteArray piece = read(pos, std::min(kPiece, to - pos));
            if (piece.isEmpty())
                break;
            const auto *data = reinterpret_cast<const quint8 *>(piece.constData());
            for (qsizetype i = 0; i < piece.size(); ++i) {
                rolling = (rolling << 1) + gear[data[i]];
                hash = (hash ^ data[i]) * 0x100000001B3ull;
                const qint64 length = pos + i + 1 - chunkStart;
                if ((length >= minimum && (rolling & mask) == 0) || length >= maximum) {
                    hashes.push_back(hash ^ quint64(length));
                    chunkStart = pos + i + 1;
                    starts.push_back(chunkStart);
                    rolling = 0;
                    hash = 0xCBF29CE484222325ull;
                }
            }
            pos += piece.size();
        }
        if (chunkStart < to) {
            hashes.push_back(hash ^ quint64(to - chunkStart));
            starts.push_back(to);
        }
    }

    // Joining short equal runs can leave equal bytes at the ends of a change of two lengths
    // (an insertion next to a few changed bytes): they become equal again.
    std::vector<ByteDiffBlock> trimChanged(std::vector<ByteDiffBlock> blocks) const
    {
        Builder out(std::numeric_limits<int>::max());
        for (const ByteDiffBlock &b : blocks) {
            if (b.kind != Kind::Changed || b.leftLength == b.rightLength || b.leftLength > kByteLevel || b.rightLength > kByteLevel) {
                out.add(b.kind == Kind::Equal, b.leftStart, b.leftLength, b.rightStart, b.rightLength);
                continue;
            }
            check();
            const QByteArray x = m_left(b.leftStart, b.leftLength);
            const QByteArray y = m_right(b.rightStart, b.rightLength);
            const qsizetype m = std::min(x.size(), y.size());
            qsizetype prefix = 0;
            while (prefix < m && x[prefix] == y[prefix])
                ++prefix;
            qsizetype suffix = 0;
            while (suffix < m - prefix && x[x.size() - 1 - suffix] == y[y.size() - 1 - suffix])
                ++suffix;
            out.add(true, b.leftStart, prefix, b.rightStart, prefix);
            out.add(false, b.leftStart + prefix, x.size() - prefix - suffix, b.rightStart + prefix, y.size() - prefix - suffix);
            out.add(true, b.leftStart + x.size() - suffix, suffix, b.rightStart + y.size() - suffix, suffix);
        }
        return std::move(out.blocks);
    }

    // Deleted bytes that come back inserted elsewhere: a moved block.
    void pairMoved(std::vector<ByteDiffBlock> &blocks) const
    {
        const auto hashOf = [](const QByteArray &bytes) {
            quint64 hash = 0xCBF29CE484222325ull;
            for (const char c : bytes)
                hash = (hash ^ quint8(c)) * 0x100000001B3ull;
            return hash;
        };
        const auto movable = [](qint64 length) { return length >= kMinMoved && length <= kMaxMovedBytes; };
        qint64 budget = kMovedBudget;
        QMultiHash<quint64, int> inserted;
        for (size_t k = 0; k < blocks.size() && budget > 0; ++k) {
            const ByteDiffBlock &b = blocks[k];
            if (b.kind == Kind::Inserted && movable(b.rightLength)) {
                check();
                budget -= b.rightLength;
                inserted.insert(hashOf(m_right(b.rightStart, b.rightLength)) ^ quint64(b.rightLength), int(k));
            }
        }
        if (inserted.isEmpty())
            return;
        for (size_t k = 0; k < blocks.size() && budget > 0; ++k) {
            ByteDiffBlock &b = blocks[k];
            if (b.kind != Kind::Deleted || !movable(b.leftLength))
                continue;
            check();
            budget -= b.leftLength;
            const QByteArray bytes = m_left(b.leftStart, b.leftLength);
            const quint64 key = hashOf(bytes) ^ quint64(b.leftLength);
            for (auto it = inserted.find(key); it != inserted.end() && it.key() == key; ++it) {
                ByteDiffBlock &other = blocks[size_t(it.value())];
                if (other.movedTo >= 0 || other.rightLength != b.leftLength
                    || m_right(other.rightStart, other.rightLength) != bytes)
                    continue;
                other.movedTo = int(k);
                b.movedTo = it.value();
                break;
            }
        }
    }

    ByteDiffResult result(bool aligned)
    {
        ByteDiffResult result;
        result.leftSize = m_leftSize;
        result.rightSize = m_rightSize;
        result.aligned = aligned;
        result.approximate = m_approximate;
        result.blocks = m_builder.finish();
        if (aligned)
            result.blocks = trimChanged(std::move(result.blocks));
        if (aligned)
            pairMoved(result.blocks);
        result.complete = true;
        return result;
    }

    const Reader &m_left;
    const Reader &m_right;
    qint64 m_leftSize;
    qint64 m_rightSize;
    std::stop_token m_stop;
    Builder m_builder;
    bool m_approximate = false;
};

} // namespace

ByteDiffResult compare(const Reader &left, qint64 leftSize, const Reader &right, qint64 rightSize, const ByteDiffOptions &options,
                       std::stop_token stop)
{
    try {
        Comparer comparer(left, leftSize, right, rightSize, options, stop);
        return options.align ? comparer.aligned() : comparer.sameOffsets();
    } catch (const Cancelled &) {
        ByteDiffResult result;
        result.leftSize = leftSize;
        result.rightSize = rightSize;
        result.aligned = options.align;
        return result; // not complete
    }
}

ByteDiffResult compare(const QByteArray &left, const QByteArray &right, const ByteDiffOptions &options)
{
    const Reader readLeft = [&left](qint64 offset, qint64 length) { return left.mid(offset, length); };
    const Reader readRight = [&right](qint64 offset, qint64 length) { return right.mid(offset, length); };
    return compare(readLeft, left.size(), readRight, right.size(), options);
}

} // namespace ByteDiff

} // namespace wplus
