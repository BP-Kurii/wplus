#include "Lzx.h"

#include <QCoreApplication>

#include <algorithm>
#include <cstring>

namespace wplus::archives {

namespace {

constexpr int kFrame = 32768;
constexpr int kMainChars = 256;
constexpr int kLengths = 249;
constexpr int kMinMatch = 2;
constexpr quint16 kNoCode = 0xFFFF;

int positionSlots(int windowBits)
{
    return windowBits == 21 ? 50 : windowBits == 20 ? 42 : windowBits * 2;
}

struct Slots
{
    std::array<quint8, 51> extra{};
    std::array<quint32, 51> base{};
    Slots()
    {
        quint32 b = 0;
        for (int i = 0; i < 51; ++i) {
            extra[size_t(i)] = quint8(i < 4 ? 0 : std::min((i - 2) / 2, 17));
            base[size_t(i)] = b;
            b += 1u << extra[size_t(i)];
        }
    }
};

const Slots &slotTable()
{
    static const Slots s;
    return s;
}

} // namespace

// 16-bit little-endian words, each read from its highest bit.
class LzxDecoder::Bits
{
public:
    explicit Bits(const QByteArray &data)
        : m_data(data)
    {
    }
    quint32 peek(int n) const
    {
        if (n == 0)
            return 0;
        const qint64 w = m_pos / 16;
        const int off = int(m_pos % 16);
        const quint64 v = (quint64(word(w)) << 32) | (quint64(word(w + 1)) << 16) | word(w + 2);
        return quint32(v >> (48 - off - n)) & ((1u << n) - 1);
    }
    void skip(int n) { m_pos += n; }
    quint32 get(int n)
    {
        const quint32 v = peek(n);
        m_pos += n;
        return v;
    }
    // Uncompressed blocks: 1 to 16 bits up to the next word.
    void alignAfterHeader() { m_pos = (m_pos / 16 + 1) * 16; }
    qint64 bytePosition() const { return m_pos / 8; }
    void setBytePosition(qint64 at) { m_pos = at * 8; }
    bool overrun() const { return m_pos > qint64(m_data.size()) * 8; }
    const QByteArray &data() const { return m_data; }

private:
    quint32 word(qint64 i) const
    {
        const qint64 at = i * 2;
        const quint32 lo = at < m_data.size() ? uchar(m_data[qsizetype(at)]) : 0;
        const quint32 hi = at + 1 < m_data.size() ? uchar(m_data[qsizetype(at + 1)]) : 0;
        return lo | (hi << 8);
    }

    const QByteArray &m_data;
    qint64 m_pos = 0;
};

bool LzxDecoder::Tree::build()
{
    int maxLength = 0;
    std::array<int, 17> count{};
    for (const quint8 l : lengths) {
        if (l > 16)
            return false;
        ++count[l];
        maxLength = std::max<int>(maxLength, l);
    }
    bits = maxLength;
    table.assign(size_t(1) << maxLength, kNoCode);
    if (maxLength == 0)
        return true; // no codes: fine until a symbol is needed
    // The first code of each length, in canonical order.
    quint32 code = 0;
    std::array<quint32, 18> next{};
    for (int l = 1; l <= 16; ++l) {
        next[size_t(l)] = code;
        code = (code + quint32(count[size_t(l)])) << 1;
    }
    for (size_t s = 0; s < lengths.size(); ++s) {
        const int l = lengths[s];
        if (l == 0)
            continue;
        const quint32 c = next[size_t(l)]++;
        if (c >= (1u << l))
            return false; // over-full
        const quint32 first = c << (maxLength - l);
        const quint32 n = 1u << (maxLength - l);
        for (quint32 i = 0; i < n; ++i)
            table[first + i] = quint16((s << 5) | quint32(l));
    }
    return true;
}

LzxDecoder::LzxDecoder(int windowBits)
    : m_windowBits(windowBits)
    , m_window(size_t(2) << std::clamp(windowBits, 15, 21), 0) // twice the window: a frame and its overrun fit
{
    const int mainSize = kMainChars + positionSlots(m_windowBits) * 8;
    m_main.lengths.assign(size_t(mainSize), 0);
    m_length.lengths.assign(kLengths, 0);
    m_aligned.lengths.assign(8, 0);
}

bool LzxDecoder::fail()
{
    if (m_error.isEmpty())
        m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
    return false;
}

int LzxDecoder::symbol(Bits &bits, const Tree &tree)
{
    if (tree.bits == 0)
        return -1;
    const quint16 entry = tree.table[bits.peek(tree.bits)];
    if (entry == kNoCode)
        return -1;
    bits.skip(entry & 31);
    return entry >> 5;
}

bool LzxDecoder::readLengths(Bits &bits, Tree &tree, int first, int last)
{
    Tree pre;
    pre.lengths.resize(20);
    for (quint8 &l : pre.lengths)
        l = quint8(bits.get(4));
    if (!pre.build())
        return false;
    std::vector<quint8> &lens = tree.lengths;
    for (int x = first; x < last;) {
        int z = symbol(bits, pre);
        if (z < 0)
            return false;
        int run = 1;
        if (z == 17 || z == 18) {
            run = z == 17 ? 4 + int(bits.get(4)) : 20 + int(bits.get(5));
            if (x + run > int(lens.size()))
                return false;
            std::fill_n(lens.begin() + x, run, quint8(0));
            x += run;
            continue;
        }
        if (z == 19) {
            run = 4 + int(bits.get(1));
            z = symbol(bits, pre);
            if (z < 0 || z > 16)
                return false;
        }
        if (x + run > int(lens.size()))
            return false;
        int value = lens[size_t(x)] - z;
        if (value < 0)
            value += 17;
        std::fill_n(lens.begin() + x, run, quint8(value));
        x += run;
    }
    return !bits.overrun();
}

bool LzxDecoder::blockHeader(Bits &bits)
{
    if (m_padding) { // the byte after an odd uncompressed block
        bits.setBytePosition(bits.bytePosition() + 1);
        m_padding = false;
    }
    m_blockType = int(bits.get(3));
    const quint32 high = bits.get(16);
    m_blockLength = (high << 8) | bits.get(8);
    m_blockLeft = m_blockLength;
    switch (m_blockType) {
    case 2: // aligned offsets: their tree first
        for (quint8 &l : m_aligned.lengths)
            l = quint8(bits.get(3));
        if (!m_aligned.build())
            return false;
        [[fallthrough]];
    case 1: { // verbatim
        const int mainSize = int(m_main.lengths.size());
        if (!readLengths(bits, m_main, 0, kMainChars) || !readLengths(bits, m_main, kMainChars, mainSize)
            || !m_main.build() || !readLengths(bits, m_length, 0, kLengths) || !m_length.build())
            return false;
        return true;
    }
    case 3: { // uncompressed: aligned, the three repeated offsets, then the bytes
        bits.alignAfterHeader();
        const qint64 at = bits.bytePosition();
        const QByteArray &data = bits.data();
        if (at + 12 > data.size())
            return false;
        for (int i = 0; i < 3; ++i) {
            const qint64 p = at + 4 * i;
            m_repeat[size_t(i)] = quint32(uchar(data[qsizetype(p)])) | (quint32(uchar(data[qsizetype(p + 1)])) << 8)
                                  | (quint32(uchar(data[qsizetype(p + 2)])) << 16) | (quint32(uchar(data[qsizetype(p + 3)])) << 24);
        }
        bits.setBytePosition(at + 12);
        return true;
    }
    default:
        return false;
    }
}

bool LzxDecoder::frame(const QByteArray &input, int size, QByteArray &out)
{
    if (!m_error.isEmpty())
        return false;
    if (!validWindow(m_windowBits) || size < 0 || size > kFrame)
        return fail();
    Bits bits(input);
    if (!m_started) {
        m_started = true;
        if (bits.get(1)) {
            const quint32 high = bits.get(16);
            m_intelSize = qint32((high << 16) | bits.get(16));
        }
    }
    const quint64 frameEnd = m_frameStart + quint64(size);
    const quint32 windowSize = 1u << m_windowBits;
    const quint32 windowMask = quint32(m_window.size()) - 1;
    const Slots &s = slotTable();
    while (m_total < frameEnd) {
        if (m_blockLeft == 0 && !blockHeader(bits))
            return fail();
        if (m_blockLeft == 0)
            continue;
        if (m_blockType == 3) {
            const quint32 take = quint32(std::min<quint64>(m_blockLeft, frameEnd - m_total));
            const qint64 at = bits.bytePosition();
            if (at + take > input.size())
                return fail();
            for (quint32 i = 0; i < take; ++i)
                m_window[size_t((m_total + i) & windowMask)] = input[qsizetype(at + i)];
            m_total += take;
            m_blockLeft -= take;
            bits.setBytePosition(at + take);
            if (m_blockLeft == 0 && (m_blockLength & 1))
                m_padding = true;
            continue;
        }
        // Verbatim or aligned: symbols until the block or the frame ends (a match may run past).
        while (m_blockLeft > 0 && m_total < frameEnd) {
            const int main = symbol(bits, m_main);
            if (main < 0)
                return fail();
            if (main < kMainChars) {
                m_window[size_t(m_total & windowMask)] = char(main);
                ++m_total;
                --m_blockLeft;
                continue;
            }
            const int element = main - kMainChars;
            quint32 length = quint32(element & 7);
            if (length == 7) {
                const int extra = symbol(bits, m_length);
                if (extra < 0)
                    return fail();
                length += quint32(extra);
            }
            length += kMinMatch;
            const int slot = element >> 3;
            quint32 offset;
            if (slot > 2) {
                int extra = s.extra[size_t(slot)];
                offset = s.base[size_t(slot)] - 2;
                if (m_blockType == 2 && extra >= 3) {
                    if (extra > 3)
                        offset += bits.get(extra - 3) << 3;
                    const int aligned = symbol(bits, m_aligned);
                    if (aligned < 0)
                        return fail();
                    offset += quint32(aligned);
                } else {
                    offset += bits.get(extra);
                }
                m_repeat = {offset, m_repeat[0], m_repeat[1]};
            } else {
                offset = m_repeat[size_t(slot)];
                m_repeat[size_t(slot)] = m_repeat[0];
                m_repeat[0] = offset;
            }
            if (offset == 0 || offset > m_total || offset > windowSize || length > m_blockLeft)
                return fail();
            for (quint32 i = 0; i < length; ++i)
                m_window[size_t((m_total + i) & windowMask)] = m_window[size_t((m_total + i - offset) & windowMask)];
            m_total += length;
            m_blockLeft -= length;
        }
        if (bits.overrun())
            return fail();
    }
    if (bits.overrun())
        return fail();

    // The frame's bytes, with the x86 calls translated back.
    const qsizetype first = out.size();
    out.resize(first + size);
    for (int i = 0; i < size; ++i)
        out[first + i] = m_window[size_t((m_frameStart + quint64(i)) & windowMask)];
    if (m_intelSize != 0 && m_frames < 32768 && size > 10) {
        char *data = out.data() + first;
        const qint32 frameOffset = qint32(m_frames) * kFrame;
        for (int i = 0; i < size - 10; ++i) {
            if (uchar(data[i]) != 0xE8)
                continue;
            const qint32 current = frameOffset + i;
            qint32 absolute;
            std::memcpy(&absolute, data + i + 1, 4); // little-endian on our platforms
            if (absolute >= -current && absolute < m_intelSize) {
                const qint32 relative = absolute >= 0 ? absolute - current : absolute + m_intelSize;
                std::memcpy(data + i + 1, &relative, 4);
            }
            i += 4;
        }
    }
    m_frameStart = frameEnd;
    ++m_frames;
    return true;
}

} // namespace wplus::archives
