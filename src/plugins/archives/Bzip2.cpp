#include "Bzip2.h"

#include <QCoreApplication>

#include <algorithm>
#include <limits>

namespace wplus::archives {

namespace {

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}

QString checksumWrong()
{
    return QCoreApplication::translate("wplus::archives", "The checksum of the compressed data does not match: the file is damaged.");
}

quint32 crcAdd(quint32 crc, quint8 byte)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i << 24;
            for (int k = 0; k < 8; ++k)
                c = c & 0x80000000u ? (c << 1) ^ 0x04C11DB7u : c << 1;
            t[i] = c;
        }
        return t;
    }();
    return (crc << 8) ^ table[(crc >> 24) ^ byte];
}

constexpr int kMaxCodeLength = 20;
constexpr int kGroupSize = 50;
constexpr int kMaxSelectors = 18002;

// The decoding tables of one Huffman group, as bzip2 builds them.
struct Group
{
    std::array<qint32, kMaxCodeLength + 2> limit{};
    std::array<qint32, kMaxCodeLength + 2> base{};
    std::array<quint16, 258> perm{};
    int minLength = 0;

    void build(const quint8 *lengths, int alphaSize)
    {
        int maxLength = 0;
        minLength = 32;
        for (int i = 0; i < alphaSize; ++i) {
            maxLength = std::max<int>(maxLength, lengths[i]);
            minLength = std::min<int>(minLength, lengths[i]);
        }
        int pp = 0;
        for (int length = minLength; length <= maxLength; ++length)
            for (int j = 0; j < alphaSize; ++j)
                if (lengths[j] == length)
                    perm[size_t(pp++)] = quint16(j);
        std::array<qint32, kMaxCodeLength + 3> count{};
        for (int i = 0; i < alphaSize; ++i)
            ++count[size_t(lengths[i] + 1)];
        for (size_t i = 1; i < count.size(); ++i)
            count[i] += count[i - 1];
        limit.fill(0);
        base.fill(0);
        qint32 vec = 0;
        for (int length = minLength; length <= maxLength; ++length) {
            vec += count[size_t(length + 1)] - count[size_t(length)];
            limit[size_t(length)] = vec - 1;
            vec <<= 1;
        }
        base[size_t(minLength)] = count[size_t(minLength)];
        for (int length = minLength + 1; length <= maxLength; ++length)
            base[size_t(length)] = ((limit[size_t(length - 1)] + 1) << 1) - count[size_t(length)];
        for (int length = maxLength + 1; length < kMaxCodeLength + 2; ++length)
            limit[size_t(length)] = std::numeric_limits<qint32>::max();
    }
};

} // namespace

Bzip2Decoder::Bzip2Decoder(ByteInput &input, bool nsis)
    : m_in(input)
    , m_nsis(nsis)
    , m_state(nsis ? State::BlockHeader : State::StreamHeader)
{
}

bool Bzip2Decoder::need(int count)
{
    while (m_bitCount < count) {
        const int byte = m_in.get();
        if (byte < 0)
            return false;
        m_bitBuffer = (m_bitBuffer << 8) | quint64(byte);
        m_bitCount += 8;
    }
    return true;
}

quint32 Bzip2Decoder::bits(int count) // 0 at the end of the input (checked by need() before)
{
    if (!need(count)) {
        m_bitCount = 0;
        return 0;
    }
    m_bitCount -= count;
    return quint32((m_bitBuffer >> m_bitCount) & ((quint64(1) << count) - 1));
}

qint64 Bzip2Decoder::fail(const QString &error)
{
    m_state = State::Failed;
    m_error = error.isEmpty() ? damaged() : error;
    return -1;
}

bool Bzip2Decoder::streamHeader()
{
    if (!need(32) || bits(8) != 'B' || bits(8) != 'Z' || bits(8) != 'h')
        return false;
    const int level = int(bits(8)) - '0';
    if (level < 1 || level > 9)
        return false;
    m_blockSize = level;
    m_streamCrc = 0;
    return true;
}

int Bzip2Decoder::blockHeader()
{
    if (m_nsis) {
        if (!need(8))
            return -1;
        const quint32 signature = bits(8);
        if (signature == 0x17)
            return 0;
        if (signature != 0x31 || !need(24))
            return -1;
        m_origin = bits(24);
        return 1;
    }
    if (!need(48))
        return -1;
    const quint32 high = bits(24), low = bits(24);
    if (high == 0x177245 && low == 0x385090) { // the end of the stream
        if (!need(32) || bits(32) != m_streamCrc) {
            m_error = checksumWrong();
            return -1;
        }
        m_bitCount -= m_bitCount % 8;
        // Another stream after it (pbzip2, cat)? Anything else after the end is ignored.
        if (!need(32))
            return 0;
        const quint32 next = quint32(m_bitBuffer >> (m_bitCount - 32));
        if ((next >> 8) != 0x425A68u) // "BZh"
            return 0;
        if (!streamHeader())
            return -1;
        return blockHeader();
    }
    if (high != 0x314159 || low != 0x265359 || !need(57))
        return -1;
    m_expectedBlockCrc = bits(32);
    if (bits(1)) {
        m_error = QCoreApplication::translate("wplus::archives",
                                              "The BZIP2 data uses randomised blocks (bzip2 before 0.9.5), which are not supported.");
        return -1;
    }
    m_origin = bits(24);
    return 1;
}

bool Bzip2Decoder::readBlock()
{
    // The bytes in use.
    std::array<quint8, 256> unseq{};
    int inUse = 0;
    if (!need(16))
        return false;
    const quint32 ranges = bits(16);
    for (int i = 0; i < 16; ++i) {
        if (!(ranges & (0x8000u >> i)))
            continue;
        if (!need(16))
            return false;
        const quint32 used = bits(16);
        for (int j = 0; j < 16; ++j)
            if (used & (0x8000u >> j))
                unseq[size_t(inUse++)] = quint8(i * 16 + j);
    }
    if (inUse == 0)
        return false;
    const int alphaSize = inUse + 2;

    // The selectors: which Huffman group codes each run of 50 symbols (move-to-front).
    if (!need(18))
        return false;
    const int groups = int(bits(3));
    int selectors = int(bits(15));
    if (groups < 2 || groups > 6 || selectors < 1)
        return false;
    std::vector<quint8> selector(size_t(std::min(selectors, kMaxSelectors)));
    std::array<quint8, 6> order{0, 1, 2, 3, 4, 5};
    for (int i = 0; i < selectors; ++i) {
        int j = 0;
        while (true) {
            if (!need(1))
                return false;
            if (!bits(1))
                break;
            if (++j >= groups)
                return false;
        }
        if (i < kMaxSelectors) {
            const quint8 value = order[size_t(j)];
            std::memmove(order.data() + 1, order.data(), size_t(j));
            order[0] = value;
            selector[size_t(i)] = value;
        }
    }
    selectors = std::min(selectors, kMaxSelectors);

    // The code lengths of each group, as differences.
    std::array<Group, 6> tables;
    for (int t = 0; t < groups; ++t) {
        std::array<quint8, 258> lengths{};
        if (!need(5))
            return false;
        int current = int(bits(5));
        for (int i = 0; i < alphaSize; ++i) {
            while (true) {
                if (current < 1 || current > kMaxCodeLength || !need(1))
                    return false;
                if (!bits(1))
                    break;
                if (!need(1))
                    return false;
                current += bits(1) ? -1 : 1;
            }
            lengths[size_t(i)] = quint8(current);
        }
        tables[size_t(t)].build(lengths.data(), alphaSize);
    }

    // The symbols: runs of the first byte (RUNA, RUNB), move-to-front indexes, the end.
    const int endOfBlock = inUse + 1;
    const quint32 limit = quint32(m_blockSize) * 100000;
    m_tt.resize(limit);
    std::array<quint32, 256> counts{};
    std::array<quint8, 256> mtf{};
    for (int i = 0; i < 256; ++i)
        mtf[size_t(i)] = quint8(i);
    int groupIndex = -1, groupLeft = 0;
    bool bad = false;
    const auto next = [&]() -> int {
        if (groupLeft == 0) {
            if (++groupIndex >= selectors) {
                bad = true;
                return -1;
            }
            groupLeft = kGroupSize;
        }
        --groupLeft;
        const Group &group = tables[selector[size_t(groupIndex)]];
        int length = group.minLength;
        if (!need(length)) {
            bad = true;
            return -1;
        }
        qint32 code = qint32(bits(length));
        while (length <= kMaxCodeLength && code > group.limit[size_t(length)]) {
            if (!need(1)) {
                bad = true;
                return -1;
            }
            code = (code << 1) | qint32(bits(1));
            ++length;
        }
        const qint32 index = length > kMaxCodeLength ? -1 : code - group.base[size_t(length)];
        if (index < 0 || index >= alphaSize) {
            bad = true;
            return -1;
        }
        return group.perm[size_t(index)];
    };
    quint32 length = 0;
    int symbol = next();
    while (!bad) {
        if (symbol <= 1) { // a run of the byte in front
            quint32 run = 0, weight = 1;
            while (symbol <= 1 && symbol >= 0) {
                run += symbol == 0 ? weight : 2 * weight;
                weight <<= 1;
                if (weight > (1u << 21))
                    return false;
                symbol = next();
            }
            if (bad || length + run > limit)
                return false;
            const quint8 byte = unseq[mtf[0]];
            counts[byte] += run;
            std::fill(m_tt.begin() + length, m_tt.begin() + length + run, quint32(byte));
            length += run;
            continue;
        }
        if (symbol == endOfBlock)
            break;
        if (length >= limit)
            return false;
        const int n = symbol - 1;
        const quint8 index = mtf[size_t(n)];
        std::memmove(mtf.data() + 1, mtf.data(), size_t(n));
        mtf[0] = index;
        const quint8 byte = unseq[index];
        ++counts[byte];
        m_tt[length++] = byte;
        symbol = next();
    }
    if (bad || m_origin >= length)
        return false;

    // The inverse Burrows-Wheeler transform: each position learns the next one.
    std::array<quint32, 256> starts{};
    for (int i = 1; i < 256; ++i)
        starts[size_t(i)] = starts[size_t(i - 1)] + counts[size_t(i - 1)];
    for (quint32 i = 0; i < length; ++i) {
        const quint8 byte = quint8(m_tt[i] & 0xFF);
        m_tt[starts[byte]++] |= i << 8;
    }
    m_position = m_tt[m_origin] >> 8;
    m_length = length;
    m_used = 0;
    return true;
}

qint64 Bzip2Decoder::read(char *out, qint64 max)
{
    qint64 done = 0;
    while (done < max) {
        if (m_repeat > 0) {
            const qint64 n = std::min<qint64>(m_repeat, max - done);
            for (qint64 i = 0; i < n; ++i) {
                out[done++] = char(m_last);
                m_blockCrc = crcAdd(m_blockCrc, quint8(m_last));
            }
            m_repeat -= int(n);
            continue;
        }
        switch (m_state) {
        case State::StreamHeader:
            if (!streamHeader())
                return fail();
            m_state = State::BlockHeader;
            break;
        case State::BlockHeader: {
            const int header = blockHeader();
            if (header < 0)
                return fail(m_error);
            if (header == 0) {
                m_state = State::Done;
                return done;
            }
            if (!readBlock())
                return fail();
            m_blockCrc = 0xFFFFFFFFu;
            m_last = -1;
            m_run = 0;
            m_state = State::Output;
            break;
        }
        case State::Output: {
            if (m_used == m_length) {
                if (!m_nsis) {
                    m_blockCrc = ~m_blockCrc;
                    if (m_blockCrc != m_expectedBlockCrc)
                        return fail(checksumWrong());
                    m_streamCrc = ((m_streamCrc << 1) | (m_streamCrc >> 31)) ^ m_blockCrc;
                }
                m_state = State::BlockHeader;
                break;
            }
            const quint32 entry = m_tt[m_position];
            const int byte = int(entry & 0xFF);
            m_position = entry >> 8;
            ++m_used;
            if (m_run == 4) { // the number of further copies after four equal bytes
                m_repeat = byte;
                m_run = 0;
                break;
            }
            if (byte == m_last) {
                ++m_run;
            } else {
                m_run = 1;
                m_last = byte;
            }
            out[done++] = char(byte);
            m_blockCrc = crcAdd(m_blockCrc, quint8(byte));
            break;
        }
        case State::Done:
            return done;
        case State::Failed:
            return -1;
        }
    }
    return done;
}

} // namespace wplus::archives
