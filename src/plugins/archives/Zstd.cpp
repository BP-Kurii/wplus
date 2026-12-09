#include "Zstd.h"

#include <QCoreApplication>

#include <array>
#include <cstdlib>
#include <cstring>

namespace wplus::archives {

namespace {

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}

QString wrongChecksum()
{
    return QCoreApplication::translate("wplus::archives", "The checksum of the compressed data does not match: the file is damaged.");
}

QString needsDictionary()
{
    return QCoreApplication::translate("wplus::archives", "The file needs a Zstandard dictionary, which is not supported.");
}

constexpr qsizetype kMaxBlock = 128 * 1024;
constexpr quint64 kMaxWindow = quint64(1) << 31;

int highBit(quint32 v)
{
    int bit = -1;
    while (v) {
        v >>= 1;
        ++bit;
    }
    return bit;
}

quint64 loadLe64(const char *data, qsizetype size, qsizetype at)
{
    quint64 value = 0;
    for (int i = 7; i >= 0; --i)
        value = (value << 8) | (at + i >= 0 && at + i < size ? uchar(data[at + i]) : 0);
    return value;
}

quint32 mask(int n)
{
    return n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1;
}

// Bits from the start, least significant first (FSE table descriptions).
class ForwardBits
{
public:
    ForwardBits(const QByteArray &data, qsizetype start)
        : m_data(data)
        , m_bit(qint64(start) * 8)
    {
    }
    quint32 peek(int n) const
    {
        return quint32(loadLe64(m_data.constData(), m_data.size(), qsizetype(m_bit / 8)) >> (m_bit % 8)) & mask(n);
    }
    void skip(int n) { m_bit += n; }
    quint32 get(int n)
    {
        const quint32 v = peek(n);
        skip(n);
        return v;
    }
    qint64 bit() const { return m_bit; }
    bool overrun() const { return m_bit > qint64(m_data.size()) * 8; }

private:
    const QByteArray &m_data;
    qint64 m_bit;
};

// Bits from the end backwards, the highest first: the last byte's highest set bit marks the
// start (Huffman streams, sequences, FSE-coded weights).
class BackwardBits
{
public:
    BackwardBits(const char *data, qsizetype size)
        : m_data(data)
        , m_size(size)
    {
        if (size > 0 && data[size - 1] != 0)
            m_pos = qint64(size - 1) * 8 + highBit(uchar(data[size - 1]));
        else
            m_pos = -1; // no start mark: damaged
    }
    bool valid() const { return m_pos >= 0; }
    quint32 peek(int n) const
    {
        if (n == 0)
            return 0;
        const qint64 from = m_pos - n;
        if (from >= 0)
            return quint32(loadLe64(m_data, m_size, qsizetype(from / 8)) >> (from % 8)) & mask(n);
        if (m_pos <= 0)
            return 0;
        return (quint32(loadLe64(m_data, m_size, 0)) & mask(int(m_pos))) << int(-from);
    }
    quint32 get(int n)
    {
        const quint32 v = peek(n);
        m_pos -= n;
        return v;
    }
    void drop(int n) { m_pos -= n; }
    bool overflowed() const { return m_pos < 0; }
    bool empty() const { return m_pos == 0; }

private:
    const char *m_data;
    qsizetype m_size;
    qint64 m_pos = 0;
};

bool buildFse(const std::vector<int> &norm, int accuracyLog, FseTable &table)
{
    const int size = 1 << accuracyLog;
    table.accuracyLog = accuracyLog;
    table.cells.assign(size_t(size), {});
    std::vector<int> next(norm.size());
    int high = size - 1;
    for (size_t s = 0; s < norm.size(); ++s) {
        if (norm[s] == -1) {
            if (high < 0)
                return false;
            table.cells[size_t(high--)].symbol = quint16(s);
            next[s] = 1;
        } else {
            next[s] = std::max(norm[s], 0);
        }
    }
    const int step = (size >> 1) + (size >> 3) + 3;
    int position = 0;
    for (size_t s = 0; s < norm.size(); ++s)
        for (int i = 0; i < norm[s]; ++i) {
            table.cells[size_t(position)].symbol = quint16(s);
            do
                position = (position + step) & (size - 1);
            while (position > high);
        }
    if (position != 0)
        return false;
    for (FseTable::Cell &cell : table.cells) {
        const int x = next[cell.symbol]++;
        if (x <= 0)
            return false;
        cell.bits = quint8(accuracyLog - highBit(quint32(x)));
        cell.base = quint16((x << cell.bits) - size);
    }
    return true;
}

// An FSE table description at `at` (advanced past it).
bool readFse(const QByteArray &data, qsizetype &at, int maxLog, int maxSymbol, FseTable &table)
{
    ForwardBits bits(data, at);
    const int accuracyLog = int(bits.get(4)) + 5;
    if (accuracyLog > maxLog)
        return false;
    int remaining = (1 << accuracyLog) + 1;
    int threshold = 1 << accuracyLog;
    int width = accuracyLog + 1;
    int symbol = 0;
    bool previousZero = false;
    std::vector<int> norm(size_t(maxSymbol) + 1, 0);
    while (remaining > 1 && symbol <= maxSymbol) {
        if (previousZero) { // how many more symbols have probability 0
            for (;;) {
                const int repeat = int(bits.get(2));
                symbol += repeat;
                if (repeat != 3)
                    break;
            }
            previousZero = false;
            if (symbol > maxSymbol)
                break;
        }
        const int max = 2 * threshold - 1 - remaining;
        const int value = int(bits.peek(width));
        int count;
        if ((value & (threshold - 1)) < max) {
            count = value & (threshold - 1);
            bits.skip(width - 1);
        } else {
            count = value & (2 * threshold - 1);
            if (count >= threshold)
                count -= max;
            bits.skip(width);
        }
        --count;
        remaining -= std::abs(count);
        norm[size_t(symbol++)] = count;
        previousZero = count == 0;
        while (remaining < threshold && threshold > 1) {
            --width;
            threshold >>= 1;
        }
    }
    if (remaining != 1 || bits.overrun())
        return false;
    at = qsizetype((bits.bit() + 7) / 8);
    norm.resize(size_t(std::max(symbol, 1)));
    return buildFse(norm, accuracyLog, table);
}

void rleFse(int symbol, FseTable &table)
{
    table.accuracyLog = 0;
    table.cells.assign(1, {quint16(symbol), 0, 0});
}

const FseTable &predefined(int which)
{
    static const std::array<FseTable, 3> built = [] {
        static const std::vector<int> literals{4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2,
                                               2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
        static const std::vector<int> offsets{1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1,
                                              1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};
        static const std::vector<int> matches{1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                              1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                              1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
        std::array<FseTable, 3> t;
        buildFse(literals, 6, t[0]);
        buildFse(offsets, 5, t[1]);
        buildFse(matches, 6, t[2]);
        return t;
    }();
    return built[size_t(which)];
}

constexpr std::array<quint32, 36> kLiteralBase{0,  1,  2,  3,  4,  5,  6,  7,   8,   9,   10,  11,   12,   13,   14,   15,   16,    18,
                                               20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
constexpr std::array<quint8, 36> kLiteralBits{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
                                              1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr std::array<quint32, 53> kMatchBase{3,  4,  5,  6,  7,  8,  9,  10, 11, 12,  13,  14,  15,   16,   17,   18,    19,    20,
                                             21, 22, 23, 24, 25, 26, 27, 28, 29, 30,  31,  32,  33,   34,   35,   37,    39,    41,
                                             43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
constexpr std::array<quint8, 53> kMatchBits{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                            0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

bool buildHuffman(std::vector<quint8> weights, HuffmanTable &table)
{
    quint32 total = 0;
    for (const quint8 w : weights) {
        if (w > 11)
            return false;
        if (w > 0)
            total += 1u << (w - 1);
    }
    if (total == 0 || weights.size() > 255)
        return false;
    const int maxBits = highBit(total) + 1;
    const quint32 rest = (1u << maxBits) - total;
    if (rest == 0 || (rest & (rest - 1)) != 0 || maxBits > 11)
        return false;
    weights.push_back(quint8(highBit(rest) + 1)); // the last symbol's weight is implied
    std::array<quint32, 13> start{};
    std::array<quint32, 13> count{};
    for (const quint8 w : weights)
        ++count[w];
    quint32 position = 0;
    for (int w = 1; w <= maxBits; ++w) {
        start[size_t(w)] = position;
        position += count[size_t(w)] << (w - 1);
    }
    if (position != (1u << maxBits))
        return false;
    table.maxBits = maxBits;
    table.entries.assign(size_t(1) << maxBits, 0);
    for (size_t s = 0; s < weights.size(); ++s) {
        const int w = weights[s];
        if (w == 0)
            continue;
        const quint32 length = 1u << (w - 1);
        const quint16 entry = quint16((s << 8) | quint32(maxBits + 1 - w));
        for (quint32 i = 0; i < length; ++i)
            table.entries[start[size_t(w)] + i] = entry;
        start[size_t(w)] += length;
    }
    return true;
}

bool decodeHuffmanStream(const HuffmanTable &table, const char *data, qsizetype size, char *out, qsizetype count)
{
    BackwardBits bits(data, size);
    if (!bits.valid())
        return false;
    for (qsizetype i = 0; i < count; ++i) {
        const quint16 entry = table.entries[bits.peek(table.maxBits)];
        out[i] = char(entry >> 8);
        bits.drop(entry & 0xFF);
        if (bits.overflowed())
            return false;
    }
    return bits.empty();
}

} // namespace

// ---------------------------------------------------------------- XXH64

namespace {
constexpr quint64 kP1 = 11400714785074694791ull;
constexpr quint64 kP2 = 14029467366897019727ull;
constexpr quint64 kP3 = 1609587929392839161ull;
constexpr quint64 kP4 = 9650029242287828579ull;
constexpr quint64 kP5 = 2870177450012600261ull;

quint64 rotl(quint64 v, int r)
{
    return (v << r) | (v >> (64 - r));
}
quint64 round64(quint64 acc, quint64 input)
{
    return rotl(acc + input * kP2, 31) * kP1;
}
quint64 read64(const uchar *p)
{
    quint64 v = 0;
    for (int i = 7; i >= 0; --i)
        v = (v << 8) | p[i];
    return v;
}
} // namespace

void Xxh64::stripe(const uchar *p)
{
    if (!m_started) {
        m_acc = {kP1 + kP2, kP2, 0, 0 - kP1};
        m_started = true;
    }
    for (int i = 0; i < 4; ++i)
        m_acc[size_t(i)] = round64(m_acc[size_t(i)], read64(p + 8 * i));
}

void Xxh64::add(const char *data, qint64 size)
{
    const auto *p = reinterpret_cast<const uchar *>(data);
    m_total += quint64(size);
    while (size > 0) {
        if (m_pendingSize == 0 && size >= 32) {
            stripe(p);
            p += 32;
            size -= 32;
            continue;
        }
        const int take = int(std::min<qint64>(32 - m_pendingSize, size));
        std::memcpy(m_pending + m_pendingSize, p, size_t(take));
        m_pendingSize += take;
        p += take;
        size -= take;
        if (m_pendingSize == 32) {
            stripe(m_pending);
            m_pendingSize = 0;
        }
    }
}

quint64 Xxh64::value() const
{
    quint64 h;
    if (m_started) {
        h = rotl(m_acc[0], 1) + rotl(m_acc[1], 7) + rotl(m_acc[2], 12) + rotl(m_acc[3], 18);
        for (const quint64 v : m_acc)
            h = (h ^ round64(0, v)) * kP1 + kP4;
    } else {
        h = kP5;
    }
    h += m_total;
    const uchar *p = m_pending;
    int left = m_pendingSize;
    while (left >= 8) {
        h ^= round64(0, read64(p));
        h = rotl(h, 27) * kP1 + kP4;
        p += 8;
        left -= 8;
    }
    if (left >= 4) {
        h ^= quint64(p[0] | (p[1] << 8) | (p[2] << 16) | (quint32(p[3]) << 24)) * kP1;
        h = rotl(h, 23) * kP2 + kP3;
        p += 4;
        left -= 4;
    }
    while (left > 0) {
        h ^= *p * kP5;
        h = rotl(h, 11) * kP1;
        ++p;
        --left;
    }
    h ^= h >> 33;
    h *= kP2;
    h ^= h >> 29;
    h *= kP3;
    h ^= h >> 32;
    return h;
}

// ---------------------------------------------------------------- ZstdDecoder

ZstdDecoder::ZstdDecoder(ByteInput &input)
    : m_in(input)
{
}

bool ZstdDecoder::fail(const QString &error)
{
    if (m_error.isEmpty())
        m_error = error.isEmpty() ? damaged() : error;
    return false;
}

bool ZstdDecoder::frameHeader()
{
    for (;;) {
        const QByteArray magic = m_in.read(4);
        if (magic.isEmpty()) {
            if (!m_started)
                return fail();
            m_ended = true;
            return false;
        }
        if (magic.size() < 4)
            return fail();
        const quint32 value = quint32(le(magic, 0, 4));
        if ((value & 0xFFFFFFF0u) == 0x184D2A50u) { // skippable frame
            const qint64 length = qint64(le(m_in.read(4), 0, 4));
            m_in.seek(m_in.position() + length);
            continue;
        }
        if (value != 0xFD2FB528u)
            return fail();
        break;
    }
    m_started = true;
    const int descriptor = m_in.get();
    if (descriptor < 0 || (descriptor & 0x08))
        return fail();
    const bool single = descriptor & 0x20;
    if (!single) {
        const int window = m_in.get();
        if (window < 0)
            return fail();
        const int exponent = window >> 3;
        const quint64 base = quint64(1) << (10 + exponent);
        m_windowSize = base + (base / 8) * quint64(window & 7);
    }
    static const int kDictionary[] = {0, 1, 2, 4};
    const int dictionaryBytes = kDictionary[descriptor & 3];
    if (dictionaryBytes > 0 && le(m_in.read(dictionaryBytes), 0, dictionaryBytes) != 0)
        return fail(needsDictionary());
    const int contentFlag = descriptor >> 6;
    const int contentBytes = contentFlag == 0 ? (single ? 1 : 0) : 1 << contentFlag;
    m_contentSize = -1;
    if (contentBytes > 0) {
        m_contentSize = qint64(le(m_in.read(contentBytes), 0, contentBytes));
        if (contentBytes == 2)
            m_contentSize += 256;
    }
    if (single)
        m_windowSize = quint64(std::max<qint64>(m_contentSize, 0));
    if (m_windowSize > kMaxWindow)
        return fail();
    m_checksum = descriptor & 0x04;
    m_hash = Xxh64();
    m_repeat = {1, 4, 8};
    m_huffman = {};
    m_literalLengths = {};
    m_offsets = {};
    m_matchLengths = {};
    m_frameOutput = 0;
    m_window.clear();
    m_delivered = 0;
    m_inFrame = true;
    m_lastBlock = false;
    return true;
}

bool ZstdDecoder::block()
{
    // Keep the window, drop what is older (only when everything has been handed out).
    const size_t keep = size_t(std::min<quint64>(m_windowSize, m_frameOutput));
    if (m_window.size() > 2 * keep + 2 * size_t(kMaxBlock)) {
        const size_t drop = m_window.size() - keep;
        m_window.erase(m_window.begin(), m_window.begin() + qsizetype(drop));
        m_delivered -= drop;
    }
    const QByteArray header = m_in.read(3);
    if (header.size() < 3)
        return fail();
    const quint32 bits = quint32(le(header, 0, 3));
    m_lastBlock = bits & 1;
    const int type = (bits >> 1) & 3;
    const qsizetype size = qsizetype(bits >> 3);
    const qsizetype limit = kMaxBlock;
    const size_t before = m_window.size();
    if (type == 0) {
        const QByteArray raw = m_in.read(size);
        if (raw.size() < size || size > kMaxBlock)
            return fail();
        m_window.insert(m_window.end(), raw.begin(), raw.end());
    } else if (type == 1) {
        const int byte = m_in.get();
        if (byte < 0 || size > kMaxBlock)
            return fail();
        m_window.insert(m_window.end(), size_t(size), char(byte));
    } else if (type == 2) {
        if (size > limit)
            return fail();
        const QByteArray data = m_in.read(size);
        if (data.size() < size || !compressedBlock(data))
            return fail();
    } else {
        return fail();
    }
    const size_t added = m_window.size() - before;
    if (m_checksum)
        m_hash.add(m_window.data() + before, qint64(added));
    m_frameOutput += added;
    return true;
}

bool ZstdDecoder::huffmanTable(const QByteArray &data, qsizetype &at)
{
    if (at >= data.size())
        return false;
    const int header = uchar(data[at++]);
    std::vector<quint8> weights;
    if (header >= 128) { // 4 bits per weight
        const int count = header - 127;
        if (at + (count + 1) / 2 > data.size())
            return false;
        for (int i = 0; i < count; ++i) {
            const int byte = uchar(data[at + i / 2]);
            weights.push_back(quint8(i % 2 == 0 ? byte >> 4 : byte & 15));
        }
        at += (count + 1) / 2;
    } else { // FSE-coded weights, two states taking turns
        if (at + header > data.size())
            return false;
        const QByteArray region = data.mid(at, header);
        at += header;
        qsizetype used = 0;
        FseTable table;
        if (!readFse(region, used, 6, 255, table) || used >= region.size())
            return false;
        BackwardBits bits(region.constData() + used, region.size() - used);
        if (!bits.valid())
            return false;
        const int log = table.accuracyLog;
        quint32 s1 = bits.get(log);
        quint32 s2 = bits.get(log);
        const auto symbol = [&](quint32 s) { return quint8(table.cells[s].symbol); };
        const auto update = [&](quint32 &s) { s = table.cells[s].base + bits.get(table.cells[s].bits); };
        for (;;) {
            if (weights.size() >= 255)
                return false;
            weights.push_back(symbol(s1));
            update(s1);
            if (bits.overflowed()) {
                weights.push_back(symbol(s2));
                break;
            }
            weights.push_back(symbol(s2));
            update(s2);
            if (bits.overflowed()) {
                weights.push_back(symbol(s1));
                break;
            }
        }
    }
    return buildHuffman(std::move(weights), m_huffman);
}

bool ZstdDecoder::literals(const QByteArray &data, qsizetype &at, std::vector<char> &out)
{
    if (data.isEmpty())
        return false;
    const int first = uchar(data[0]);
    const int type = first & 3;
    const int format = (first >> 2) & 3;
    if (type <= 1) { // raw or RLE
        qsizetype size;
        if (format == 0 || format == 2) {
            size = first >> 3;
            at = 1;
        } else if (format == 1) {
            size = qsizetype((first >> 4) + (le(data, 1, 1) << 4));
            at = 2;
        } else {
            size = qsizetype((first >> 4) + (le(data, 1, 1) << 4) + (le(data, 2, 1) << 12));
            at = 3;
        }
        if (size > kMaxBlock)
            return false;
        if (type == 0) {
            if (at + size > data.size())
                return false;
            out.assign(data.constData() + at, data.constData() + at + size);
            at += size;
        } else {
            if (at >= data.size())
                return false;
            out.assign(size_t(size), data[at]);
            at += 1;
        }
        return true;
    }
    const int headerSize = format <= 1 ? 3 : format == 2 ? 4 : 5;
    const int width = format <= 1 ? 10 : format == 2 ? 14 : 18;
    if (headerSize > data.size())
        return false;
    const quint64 header = le(data, 0, headerSize);
    const qsizetype regenerated = qsizetype((header >> 4) & mask(width));
    const qsizetype compressed = qsizetype((header >> (4 + width)) & mask(width));
    at = headerSize;
    const qsizetype end = at + compressed;
    if (end > data.size() || regenerated > kMaxBlock)
        return false;
    if (type == 2) {
        if (!huffmanTable(data, at) || at > end)
            return false;
    } else if (!m_huffman.valid()) {
        return false;
    }
    out.assign(size_t(regenerated), 0);
    if (format == 0) { // one stream
        if (!decodeHuffmanStream(m_huffman, data.constData() + at, end - at, out.data(), regenerated))
            return false;
    } else { // four streams after a jump table
        if (at + 6 > end)
            return false;
        const qsizetype s1 = qsizetype(le(data, at, 2));
        const qsizetype s2 = qsizetype(le(data, at + 2, 2));
        const qsizetype s3 = qsizetype(le(data, at + 4, 2));
        const qsizetype s4 = end - at - 6 - s1 - s2 - s3;
        const qsizetype part = (regenerated + 3) / 4;
        if (s4 < 0 || regenerated - 3 * part < 0)
            return false;
        const qsizetype sizes[4] = {s1, s2, s3, s4};
        const qsizetype counts[4] = {part, part, part, regenerated - 3 * part};
        qsizetype from = at + 6;
        qsizetype written = 0;
        for (int i = 0; i < 4; ++i) {
            if (!decodeHuffmanStream(m_huffman, data.constData() + from, sizes[i], out.data() + written, counts[i]))
                return false;
            from += sizes[i];
            written += counts[i];
        }
    }
    at = end;
    return true;
}

bool ZstdDecoder::compressedBlock(const QByteArray &data)
{
    std::vector<char> literalBytes;
    qsizetype at = 0;
    if (!literals(data, at, literalBytes))
        return false;
    return sequences(data, at, literalBytes);
}

bool ZstdDecoder::sequences(const QByteArray &data, qsizetype at, const std::vector<char> &literalBytes)
{
    if (at >= data.size())
        return false;
    int count = uchar(data[at++]);
    if (count >= 128) {
        if (count < 255) {
            count = ((count - 128) << 8) + int(le(data, at, 1));
            at += 1;
        } else {
            count = int(le(data, at, 2)) + 0x7F00;
            at += 2;
        }
    }
    if (count == 0) {
        m_window.insert(m_window.end(), literalBytes.begin(), literalBytes.end());
        return at <= data.size();
    }
    if (at >= data.size())
        return false;
    const int modes = uchar(data[at++]);
    if (modes & 3)
        return false;
    struct Kind
    {
        FseTable *table;
        int mode;
        int maxLog;
        int maxSymbol;
        int which;
    };
    const Kind kinds[3] = {{&m_literalLengths, modes >> 6, 9, 35, 0},
                           {&m_offsets, (modes >> 4) & 3, 8, 31, 1},
                           {&m_matchLengths, (modes >> 2) & 3, 9, 52, 2}};
    for (const Kind &k : kinds) {
        if (k.mode == 0) {
            *k.table = predefined(k.which);
        } else if (k.mode == 1) {
            if (at >= data.size() || uchar(data[at]) > k.maxSymbol)
                return false;
            rleFse(uchar(data[at++]), *k.table);
        } else if (k.mode == 2) {
            if (!readFse(data, at, k.maxLog, k.maxSymbol, *k.table))
                return false;
        } else if (!k.table->valid()) {
            return false;
        }
    }
    if (at >= data.size())
        return false;
    BackwardBits bits(data.constData() + at, data.size() - at);
    if (!bits.valid())
        return false;
    quint32 ll = bits.get(m_literalLengths.accuracyLog);
    quint32 of = bits.get(m_offsets.accuracyLog);
    quint32 ml = bits.get(m_matchLengths.accuracyLog);
    size_t literal = 0;
    const size_t blockStart = m_window.size();
    for (int i = 0; i < count; ++i) {
        const int llCode = m_literalLengths.cells[ll].symbol;
        const int ofCode = m_offsets.cells[of].symbol;
        const int mlCode = m_matchLengths.cells[ml].symbol;
        if (llCode > 35 || mlCode > 52 || ofCode > 31)
            return false;
        const quint32 offsetValue = (1u << ofCode) + bits.get(ofCode);
        const quint32 matchLength = kMatchBase[size_t(mlCode)] + bits.get(kMatchBits[size_t(mlCode)]);
        const quint32 literalLength = kLiteralBase[size_t(llCode)] + bits.get(kLiteralBits[size_t(llCode)]);
        quint32 offset;
        if (offsetValue > 3) {
            offset = offsetValue - 3;
            m_repeat = {offset, m_repeat[0], m_repeat[1]};
        } else {
            const int index = int(offsetValue) - 1 + (literalLength == 0 ? 1 : 0);
            if (index == 0) {
                offset = m_repeat[0];
            } else {
                offset = index == 3 ? m_repeat[0] - 1 : m_repeat[size_t(index)];
                if (index > 1)
                    m_repeat[2] = m_repeat[1];
                m_repeat[1] = m_repeat[0];
                m_repeat[0] = offset;
            }
        }
        if (i != count - 1) {
            ll = m_literalLengths.cells[ll].base + bits.get(m_literalLengths.cells[ll].bits);
            ml = m_matchLengths.cells[ml].base + bits.get(m_matchLengths.cells[ml].bits);
            of = m_offsets.cells[of].base + bits.get(m_offsets.cells[of].bits);
        }
        if (bits.overflowed() || literal + literalLength > literalBytes.size())
            return false;
        m_window.insert(m_window.end(), literalBytes.begin() + qsizetype(literal),
                        literalBytes.begin() + qsizetype(literal + literalLength));
        literal += literalLength;
        const quint64 produced = m_frameOutput + (m_window.size() - blockStart);
        if (offset == 0 || offset > produced || offset > m_window.size() || offset > m_windowSize)
            return false;
        if (m_window.size() - blockStart + matchLength > size_t(kMaxBlock))
            return false;
        size_t from = m_window.size() - offset;
        for (quint32 k = 0; k < matchLength; ++k)
            m_window.push_back(m_window[from++]);
    }
    if (!bits.empty())
        return false;
    m_window.insert(m_window.end(), literalBytes.begin() + qsizetype(literal), literalBytes.end());
    return m_window.size() - blockStart <= size_t(kMaxBlock);
}

qint64 ZstdDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    for (;;) {
        if (m_delivered < m_window.size()) {
            const qint64 n = std::min<qint64>(max, qint64(m_window.size() - m_delivered));
            std::memcpy(out, m_window.data() + m_delivered, size_t(n));
            m_delivered += size_t(n);
            return n;
        }
        if (m_ended)
            return 0;
        if (!m_inFrame) {
            if (!frameHeader())
                return m_error.isEmpty() ? 0 : -1;
            continue;
        }
        if (m_lastBlock) { // the frame's end: its size and checksum
            m_inFrame = false;
            if (m_contentSize >= 0 && quint64(m_contentSize) != m_frameOutput)
                return fail(), -1;
            if (m_checksum) {
                const QByteArray sum = m_in.read(4);
                if (sum.size() < 4)
                    return fail(), -1;
                if (quint32(le(sum, 0, 4)) != quint32(m_hash.value()))
                    return fail(wrongChecksum()), -1;
            }
            continue;
        }
        if (!block())
            return -1;
    }
}

} // namespace wplus::archives
