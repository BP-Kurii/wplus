#include "Lzh.h"

#include <QCoreApplication>

namespace wplus::archives {

namespace {

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}

constexpr int kCharCodes = 510; // NC: 256 bytes and match lengths 3 to 256
constexpr int kPtCodes = 19;    // NT: the code for the lengths of the character code
constexpr int kWindowBits = 16; // enough for every method (the largest distance is 64 KB)

} // namespace

// ---------------------------------------------------------------- LzhCode

void LzhCode::single(int symbol)
{
    m_single = symbol;
    m_fast.clear();
    m_symbols.clear();
}

bool LzhCode::build(const std::vector<quint8> &lengths)
{
    m_single = -1;
    m_count.fill(0);
    for (const quint8 length : lengths) {
        if (length > 16)
            return false;
        ++m_count[length];
    }
    m_count[0] = 0;
    int left = 1;
    int used = 0;
    for (int length = 1; length <= 16; ++length) {
        left = (left << 1) - m_count[length];
        if (left < 0)
            return false; // more codes than there is room for
        used += m_count[length];
    }
    if (used == 0)
        return false;
    std::array<int, 18> offset{};
    for (int length = 1; length <= 16; ++length)
        offset[length + 1] = offset[length] + m_count[length];
    m_symbols.assign(size_t(used), 0);
    std::array<quint32, 17> next{};
    quint32 code = 0;
    for (int length = 1; length <= 16; ++length) {
        code = (code + m_count[length - 1]) << 1;
        next[length] = code;
    }
    m_fast.assign(size_t(1) << kFast, 0);
    for (int symbol = 0; symbol < int(lengths.size()); ++symbol) {
        const int length = lengths[size_t(symbol)];
        if (length == 0)
            continue;
        m_symbols[size_t(offset[length]++)] = quint16(symbol);
        const quint32 c = next[length]++;
        if (length <= kFast) {
            const quint32 first = c << (kFast - length);
            for (quint32 i = 0; i < (1u << (kFast - length)); ++i)
                m_fast[first + i] = quint16((symbol << 5) | length);
        }
    }
    return true;
}

int LzhCode::decode(MsbBits &bits) const
{
    if (m_single >= 0)
        return m_single;
    if (m_fast.empty())
        return -1;
    const quint16 entry = m_fast[bits.peek(kFast)];
    if (entry != 0) {
        bits.drop(entry & 31);
        return entry >> 5;
    }
    // A longer code: count through the lengths (canonical codes).
    quint32 first = 0;
    int index = 0;
    for (int length = 1; length <= 16; ++length) {
        const quint32 code = bits.peek(length);
        const int count = m_count[length];
        if (code - first < quint32(count)) {
            bits.drop(length);
            return m_symbols[size_t(index + int(code - first))];
        }
        index += count;
        first = (first + quint32(count)) << 1;
    }
    return -1;
}

// ---------------------------------------------------------------- LzhDecoder

LzhDecoder::LzhDecoder(ByteInput &input, int dictionaryBits, qint64 size)
    : m_bits(input)
    , m_positionCodes(dictionaryBits <= 13 ? 14 : dictionaryBits + 1)
    , m_positionBits(dictionaryBits <= 13 ? 4 : 5)
    , m_window(size_t(1) << kWindowBits, 0)
    , m_mask((1u << kWindowBits) - 1)
    , m_left(size)
{
}

qint64 LzhDecoder::fail()
{
    if (m_error.isEmpty())
        m_error = damaged();
    return -1;
}

bool LzhDecoder::readPtLengths(LzhCode &code, int count, int bits, int special)
{
    const int n = int(m_bits.get(bits));
    if (n == 0) {
        const int symbol = int(m_bits.get(bits));
        if (symbol >= count)
            return false;
        code.single(symbol);
        return true;
    }
    if (n > count)
        return false;
    std::vector<quint8> lengths(size_t(count), 0);
    int i = 0;
    while (i < n) {
        int length = int(m_bits.get(3));
        if (length == 7)
            while (m_bits.get(1) == 1)
                if (++length > 16)
                    return false;
        lengths[size_t(i++)] = quint8(length);
        if (i == special)
            for (int zeros = int(m_bits.get(2)); zeros > 0 && i < count; --zeros)
                lengths[size_t(i++)] = 0;
    }
    return code.build(lengths);
}

bool LzhDecoder::readCharLengths()
{
    const int n = int(m_bits.get(9));
    if (n == 0) {
        const int symbol = int(m_bits.get(9));
        if (symbol >= kCharCodes)
            return false;
        m_char.single(symbol);
        return true;
    }
    if (n > kCharCodes)
        return false;
    std::vector<quint8> lengths(kCharCodes, 0);
    int i = 0;
    while (i < n) {
        const int c = m_pt.decode(m_bits);
        if (c < 0)
            return false;
        if (c <= 2) { // runs of unused characters
            int zeros = c == 0 ? 1 : c == 1 ? int(m_bits.get(4)) + 3 : int(m_bits.get(9)) + 20;
            for (; zeros > 0; --zeros) {
                if (i >= kCharCodes)
                    return false;
                lengths[size_t(i++)] = 0;
            }
        } else {
            lengths[size_t(i++)] = quint8(c - 2);
        }
    }
    return m_char.build(lengths);
}

bool LzhDecoder::readBlock()
{
    m_blockLeft = m_bits.get(16);
    return m_blockLeft > 0 && !m_bits.pastEnd() && readPtLengths(m_pt, kPtCodes, 5, 3) && readCharLengths()
           && readPtLengths(m_position, m_positionCodes, m_positionBits, -1);
}

qint64 LzhDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    qint64 done = 0;
    while (done < max && m_left > 0) {
        if (m_copyLeft > 0) {
            const char c = m_window[m_copyFrom++ & m_mask];
            m_window[m_at++ & m_mask] = c;
            out[done++] = c;
            --m_left;
            ++m_written;
            --m_copyLeft;
            continue;
        }
        if (m_blockLeft == 0 && !readBlock())
            return fail();
        --m_blockLeft;
        const int c = m_char.decode(m_bits);
        if (c < 0 || m_bits.pastEnd())
            return fail();
        if (c < 256) {
            m_window[m_at++ & m_mask] = char(c);
            out[done++] = char(c);
            --m_left;
            ++m_written;
            continue;
        }
        const int p = m_position.decode(m_bits);
        if (p < 0)
            return fail();
        const quint32 distance = p == 0 ? 0 : (1u << (p - 1)) + m_bits.get(p - 1);
        if (qint64(distance) >= m_written) // before the start
            return fail();
        m_copyLeft = c - 256 + 3;
        m_copyFrom = m_at - distance - 1;
    }
    return done;
}

// ---------------------------------------------------------------- ArjFastestDecoder

ArjFastestDecoder::ArjFastestDecoder(ByteInput &input, qint64 size)
    : m_bits(input)
    , m_window(size_t(1) << kWindowBits, 0)
    , m_left(size)
{
}

int ArjFastestDecoder::number(int start, int stop)
{
    int plus = 0;
    int power = 1 << start;
    int width = start;
    for (; width < stop; ++width) {
        if (m_bits.get(1) == 0)
            break;
        plus += power;
        power <<= 1;
    }
    return int(m_bits.get(width)) + plus;
}

qint64 ArjFastestDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    constexpr quint32 mask = (1u << kWindowBits) - 1;
    qint64 done = 0;
    while (done < max && m_left > 0) {
        if (m_copyLeft > 0) {
            const char c = m_window[m_copyFrom++ & mask];
            m_window[m_at++ & mask] = c;
            out[done++] = c;
            --m_left;
            ++m_written;
            --m_copyLeft;
            continue;
        }
        const int length = number(0, 7);
        if (m_bits.pastEnd()) {
            m_error = damaged();
            return -1;
        }
        if (length == 0) {
            const char c = char(m_bits.get(8));
            m_window[m_at++ & mask] = c;
            out[done++] = c;
            --m_left;
            ++m_written;
            continue;
        }
        const quint32 distance = quint32(number(9, 13));
        if (qint64(distance) >= m_written) {
            m_error = damaged();
            return -1;
        }
        m_copyLeft = length - 1 + 3;
        m_copyFrom = m_at - distance - 1;
    }
    return done;
}

// ---------------------------------------------------------------- LzhOldDecoder

LzhOldDecoder::LzhOldDecoder(ByteInput &input, Kind kind, qint64 size)
    : m_bits(input)
    , m_kind(kind)
    , m_mask(kind == Kind::Lzs ? 2047 : 4095)
    , m_window(size_t(m_mask) + 1, ' ')
    , m_left(size)
{
    if (kind == Kind::Lzs) {
        m_at = 2048 - 17;
    } else if (kind == Kind::Lz5) {
        // A run of 13 of each byte, all bytes up and down, 128 zeros, 110 spaces, 18 zeros.
        size_t at = 0;
        for (int i = 0; i < 256; ++i)
            for (int j = 0; j < 13; ++j)
                m_window[at++] = char(i);
        for (int i = 0; i < 256; ++i)
            m_window[at++] = char(i);
        for (int i = 0; i < 256; ++i)
            m_window[at++] = char(255 - i);
        for (int i = 0; i < 128; ++i)
            m_window[at++] = 0;
        for (int i = 0; i < 110; ++i)
            m_window[at++] = ' ';
        for (int i = 0; i < 18; ++i)
            m_window[at++] = 0;
        m_at = 4096 - 18;
    } else {
        m_at = 4096 - 60;
        startTree();
        // The upper 6 bits of distances: a canonical code with 1, 3, 8, 12, 24 and 16 codes of
        // 3 to 8 bits, looked up by the next 8 bits.
        constexpr int counts[] = {1, 3, 8, 12, 24, 16};
        int upper = 0;
        int code = 0;
        for (int length = 3; length <= 8; ++length) {
            for (int i = 0; i < counts[length - 3]; ++i, ++upper, ++code) {
                const int first = code << (8 - length);
                for (int j = 0; j < 1 << (8 - length); ++j)
                    m_upper[size_t(first + j)] = quint8(upper);
                m_upperLength[size_t(upper)] = quint8(length);
            }
            code <<= 1;
        }
    }
}

void LzhOldDecoder::startTree()
{
    for (int i = 0; i < kCodes; ++i) {
        m_freq[size_t(i)] = 1;
        m_son[size_t(i)] = i + kNodes;
        m_parent[size_t(i + kNodes)] = i;
    }
    for (int i = 0, j = kCodes; j < kNodes; i += 2, ++j) {
        m_freq[size_t(j)] = quint16(m_freq[size_t(i)] + m_freq[size_t(i + 1)]);
        m_son[size_t(j)] = i;
        m_parent[size_t(i)] = m_parent[size_t(i + 1)] = j;
    }
    m_freq[kNodes] = 0xFFFF;
    m_parent[kNodes - 1] = 0;
}

int LzhOldDecoder::decodeCode()
{
    int node = m_son[kNodes - 1];
    while (node < kNodes)
        node = m_son[size_t(node + int(m_bits.get(1)))];
    const int code = node - kNodes;
    update(code);
    return code;
}

// Counts the code and keeps the tree ordered by frequency (siblings swapped upwards).
void LzhOldDecoder::update(int code)
{
    if (m_freq[kNodes - 1] == 0x8000)
        rebuild();
    int c = m_parent[size_t(code + kNodes)];
    do {
        const quint16 k = ++m_freq[size_t(c)];
        int l = c + 1;
        if (k > m_freq[size_t(l)]) {
            while (k > m_freq[size_t(++l)]) {
            }
            --l;
            m_freq[size_t(c)] = m_freq[size_t(l)];
            m_freq[size_t(l)] = k;
            const int i = m_son[size_t(c)];
            m_parent[size_t(i)] = l;
            if (i < kNodes)
                m_parent[size_t(i + 1)] = l;
            const int j = m_son[size_t(l)];
            m_son[size_t(l)] = i;
            m_parent[size_t(j)] = c;
            if (j < kNodes)
                m_parent[size_t(j + 1)] = c;
            m_son[size_t(c)] = j;
            c = l;
        }
        c = m_parent[size_t(c)];
    } while (c != 0);
}

// The frequencies halved and the tree built anew.
void LzhOldDecoder::rebuild()
{
    int j = 0;
    for (int i = 0; i < kNodes; ++i) {
        if (m_son[size_t(i)] >= kNodes) {
            m_freq[size_t(j)] = quint16((m_freq[size_t(i)] + 1) / 2);
            m_son[size_t(j)] = m_son[size_t(i)];
            ++j;
        }
    }
    for (int i = 0, n = kCodes; n < kNodes; i += 2, ++n) {
        const quint16 f = quint16(m_freq[size_t(i)] + m_freq[size_t(i + 1)]);
        m_freq[size_t(n)] = f;
        int k = n - 1;
        while (f < m_freq[size_t(k)])
            --k;
        ++k;
        for (int m = n; m > k; --m) {
            m_freq[size_t(m)] = m_freq[size_t(m - 1)];
            m_son[size_t(m)] = m_son[size_t(m - 1)];
        }
        m_freq[size_t(k)] = f;
        m_son[size_t(k)] = i;
    }
    for (int i = 0; i < kNodes; ++i) {
        const int k = m_son[size_t(i)];
        if (k >= kNodes)
            m_parent[size_t(k)] = i;
        else
            m_parent[size_t(k)] = m_parent[size_t(k + 1)] = i;
    }
}

bool LzhOldDecoder::next()
{
    switch (m_kind) {
    case Kind::Lh1: {
        const int code = decodeCode();
        if (code < 256) {
            m_literal = char(code);
            m_hasLiteral = true;
            break;
        }
        const int upper = m_upper[m_bits.peek(8)];
        m_bits.drop(m_upperLength[size_t(upper)]);
        const quint32 distance = (quint32(upper) << 6) | m_bits.get(6);
        m_copyLeft = code - 253;
        m_copyFrom = m_at - distance - 1;
        break;
    }
    case Kind::Lzs:
        if (m_bits.get(1)) {
            m_literal = char(m_bits.get(8));
            m_hasLiteral = true;
        } else {
            m_copyFrom = m_bits.get(11);
            m_copyLeft = int(m_bits.get(4)) + 2;
        }
        break;
    case Kind::Lz5: {
        if (m_flags <= 1)
            m_flags = int(m_bits.get(8)) | 0x100;
        const bool literal = m_flags & 1;
        m_flags >>= 1;
        if (literal) {
            m_literal = char(m_bits.get(8));
            m_hasLiteral = true;
        } else {
            const quint32 low = m_bits.get(8);
            const quint32 high = m_bits.get(8);
            m_copyFrom = ((high & 0xF0) << 4) | low;
            m_copyLeft = int(high & 0x0F) + 3;
        }
        break;
    }
    }
    return !m_bits.pastEnd();
}

qint64 LzhOldDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    qint64 done = 0;
    while (done < max && m_left > 0) {
        if (m_copyLeft > 0 || m_hasLiteral) {
            char c;
            if (m_hasLiteral) {
                c = m_literal;
                m_hasLiteral = false;
            } else {
                c = m_window[m_copyFrom++ & m_mask];
                --m_copyLeft;
            }
            m_window[m_at++ & m_mask] = c;
            out[done++] = c;
            --m_left;
            continue;
        }
        if (!next()) {
            m_error = damaged();
            return -1;
        }
    }
    return done;
}

// ---------------------------------------------------------------- Crc16

void Crc16::add(const char *data, qint64 size)
{
    static const std::array<quint16, 256> table = [] {
        std::array<quint16, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xA001u ^ (c >> 1) : c >> 1;
            t[i] = quint16(c);
        }
        return t;
    }();
    quint16 c = m_value;
    for (qint64 i = 0; i < size; ++i)
        c = quint16(table[(c ^ uchar(data[i])) & 0xFF] ^ (c >> 8));
    m_value = c;
}

} // namespace wplus::archives
