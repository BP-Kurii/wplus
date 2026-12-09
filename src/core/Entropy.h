#pragma once

#include "core/wplus_core_export.h"

#include <QByteArrayView>

#include <array>
#include <atomic>
#include <functional>
#include <vector>

namespace wplus {

class PieceTable;

// Shannon entropy of bytes in bits per byte: 0 (one value repeated) to 8 (random,
// compressed or encrypted data). For the entropy bar of the hex view.
WPLUS_CORE_EXPORT double shannonEntropy(QByteArrayView bytes);

struct EntropyProfile
{
    qint64 blockSize = 0;       // bytes per value (the last block may be shorter)
    std::vector<float> values;  // one per block, in bits per byte
};

// The entropy of the text in about `blocks` equal blocks (fewer for small files: at least
// 1 KB each). Blocks larger than 64 KB are sampled (four spread pieces of 16 KB), so
// even a huge file costs at most `blocks` × 64 KB of reading. Empty when cancelled.
WPLUS_CORE_EXPORT EntropyProfile entropyProfile(const PieceTable &text, int blocks,
                                                const std::atomic_bool *cancelled = nullptr);

// How often each byte value occurs (View > Histogram).
struct WPLUS_CORE_EXPORT ByteHistogram
{
    std::array<qint64, 256> counts{};
    qint64 total = 0;
    bool cancelled = false;

    int distinct() const;   // values that occur
    double entropy() const; // bits per byte over all counted bytes
};

// Counts the bytes in [from, to) in pieces of 1 MB; `progress` gets the bytes done after each.
WPLUS_CORE_EXPORT ByteHistogram byteHistogram(const PieceTable &text, qint64 from, qint64 to,
                                              const std::atomic_bool *cancelled = nullptr,
                                              const std::function<void(qint64)> &progress = {});
// The first offset >= `from` (below `to`) holding `byte`; -1 if none (or cancelled).
WPLUS_CORE_EXPORT qint64 findByte(const PieceTable &text, quint8 byte, qint64 from, qint64 to,
                                  const std::atomic_bool *cancelled = nullptr);

} // namespace wplus
