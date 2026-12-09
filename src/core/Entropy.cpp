#include "Entropy.h"

#include "core/PieceTable.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace wplus {

namespace {

constexpr qint64 kMinBlock = 1024; // random bytes reach about 7.8 bits here (256 bytes: only 7.2)
constexpr qint64 kWholeBlock = 64 * 1024; // larger blocks are sampled
constexpr qint64 kSample = 16 * 1024;
constexpr int kSamples = 4;

double entropyOf(const std::array<qint64, 256> &counts, qint64 total)
{
    if (total <= 0)
        return 0;
    double bits = 0;
    for (qint64 count : counts) {
        if (count) {
            const double p = double(count) / double(total);
            bits -= p * std::log2(p);
        }
    }
    return bits;
}

void count(std::array<qint64, 256> &counts, QByteArrayView bytes)
{
    for (char c : bytes)
        ++counts[uchar(c)];
}

} // namespace

double shannonEntropy(QByteArrayView bytes)
{
    std::array<qint64, 256> counts{};
    count(counts, bytes);
    return entropyOf(counts, bytes.size());
}

EntropyProfile entropyProfile(const PieceTable &text, int blocks, const std::atomic_bool *cancelled)
{
    EntropyProfile profile;
    const qint64 size = text.size();
    if (size <= 0 || blocks <= 0)
        return profile;
    profile.blockSize = std::max(kMinBlock, (size + blocks - 1) / blocks);
    const qint64 n = (size + profile.blockSize - 1) / profile.blockSize;
    profile.values.reserve(size_t(n));
    for (qint64 i = 0; i < n; ++i) {
        if (cancelled && *cancelled)
            return {};
        const qint64 start = i * profile.blockSize;
        const qint64 length = std::min(profile.blockSize, size - start);
        std::array<qint64, 256> counts{};
        qint64 total = 0;
        if (length <= kWholeBlock) {
            const QByteArray bytes = text.read(start, length);
            count(counts, bytes);
            total = bytes.size();
        } else {
            const qint64 step = (length - kSample) / (kSamples - 1);
            for (int k = 0; k < kSamples; ++k) {
                const QByteArray bytes = text.read(start + k * step, kSample);
                count(counts, bytes);
                total += bytes.size();
            }
        }
        profile.values.push_back(float(entropyOf(counts, total)));
    }
    return profile;
}

int ByteHistogram::distinct() const
{
    return int(std::count_if(counts.begin(), counts.end(), [](qint64 c) { return c > 0; }));
}

double ByteHistogram::entropy() const
{
    if (total <= 0)
        return 0;
    double bits = 0;
    for (const qint64 c : counts) {
        if (c > 0) {
            const double p = double(c) / double(total);
            bits -= p * std::log2(p);
        }
    }
    return bits;
}

ByteHistogram byteHistogram(const PieceTable &text, qint64 from, qint64 to, const std::atomic_bool *cancelled,
                            const std::function<void(qint64)> &progress)
{
    ByteHistogram histogram;
    to = std::min(to, text.size());
    constexpr qint64 kPiece = 1 << 20;
    // Four tables, so neighbouring equal bytes do not wait for each other's increment.
    std::array<std::array<qint64, 256>, 4> partial{};
    for (qint64 at = std::max<qint64>(0, from); at < to; at += kPiece) {
        if (cancelled && *cancelled) {
            histogram.cancelled = true;
            return histogram;
        }
        const QByteArray bytes = text.read(at, std::min(kPiece, to - at));
        const auto *data = reinterpret_cast<const quint8 *>(bytes.constData());
        const qsizetype n = bytes.size();
        qsizetype i = 0;
        for (; i + 4 <= n; i += 4) {
            ++partial[0][data[i]];
            ++partial[1][data[i + 1]];
            ++partial[2][data[i + 2]];
            ++partial[3][data[i + 3]];
        }
        for (; i < n; ++i)
            ++partial[0][data[i]];
        histogram.total += n;
        if (progress)
            progress(at + n - from);
    }
    for (int b = 0; b < 256; ++b)
        histogram.counts[size_t(b)] = partial[0][size_t(b)] + partial[1][size_t(b)] + partial[2][size_t(b)] + partial[3][size_t(b)];
    return histogram;
}

qint64 findByte(const PieceTable &text, quint8 byte, qint64 from, qint64 to, const std::atomic_bool *cancelled)
{
    to = std::min(to, text.size());
    constexpr qint64 kPiece = 1 << 20;
    for (qint64 at = std::max<qint64>(0, from); at < to; at += kPiece) {
        if (cancelled && *cancelled)
            return -1;
        const QByteArray bytes = text.read(at, std::min(kPiece, to - at));
        const qsizetype found = bytes.indexOf(char(byte));
        if (found >= 0)
            return at + found;
    }
    return -1;
}

} // namespace wplus
