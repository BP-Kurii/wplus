#include "Quantum.h"

#include <QCoreApplication>

#include <algorithm>

namespace wplus::archives {

namespace {

// Match offsets and lengths as slots with extra bits.
constexpr quint32 kPositionBase[42] = {0,      1,      2,      3,      4,      6,       8,       12,     16,     24,     32,
                                       48,     64,     96,     128,    192,    256,     384,     512,    768,    1024,   1536,
                                       2048,   3072,   4096,   6144,   8192,   12288,   16384,   24576,  32768,  49152,  65536,
                                       98304,  131072, 196608, 262144, 393216, 524288,  786432,  1048576, 1572864};
constexpr quint8 kPositionExtra[42] = {0,  0,  0,  0,  1,  1,  2,  2,  3,  3,  4,  4,  5,  5,  6,  6,  7,  7,  8,  8,  9,
                                       9,  10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18, 19, 19};
constexpr quint8 kLengthBase[27] = {0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 18, 22, 26, 30, 38, 46, 54, 62, 78, 94, 110, 126, 158, 190, 222, 254};
constexpr quint8 kLengthExtra[27] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

constexpr int kFrameSize = 32768;

// Bits from the most significant one of each byte; zeros after the end.
class BitReader
{
public:
    explicit BitReader(const QByteArray &data)
        : m_data(data)
    {
    }
    quint32 bit()
    {
        const qsizetype byte = m_at >> 3;
        const quint32 value = byte < m_data.size() ? (quint32(uchar(m_data[byte])) >> (7 - (m_at & 7))) & 1 : 0;
        ++m_at;
        return value;
    }
    quint32 bits(int n)
    {
        quint32 value = 0;
        for (int i = 0; i < n; ++i)
            value = (value << 1) | bit();
        return value;
    }
    bool overran() const { return (m_at >> 3) > m_data.size() + 4; }

private:
    const QByteArray &m_data;
    qint64 m_at = 0;
};

class Arithmetic
{
public:
    explicit Arithmetic(BitReader &bits)
        : m_bits(bits)
        , m_code(quint16(bits.bits(16)))
    {
    }
    int symbol(QuantumDecoder::Model &model)
    {
        auto &s = model.symbols;
        const quint32 total = s[0].cumFreq;
        quint32 range = quint32((m_high - m_low) & 0xFFFF) + 1;
        const quint32 target = quint32(((quint32(quint16(m_code - m_low)) + 1) * total - 1) / range) & 0xFFFF;
        int i = 1;
        for (; i < model.entries; ++i)
            if (s[size_t(i)].cumFreq <= target)
                break;
        const int value = s[size_t(i - 1)].symbol;
        range = quint32(m_high - m_low) + 1;
        m_high = quint16(m_low + (s[size_t(i - 1)].cumFreq * range) / total - 1);
        m_low = quint16(m_low + (s[size_t(i)].cumFreq * range) / total);
        do {
            --i;
            s[size_t(i)].cumFreq = quint16(s[size_t(i)].cumFreq + 8);
        } while (i > 0);
        if (s[0].cumFreq > 3800)
            model.update();
        for (;;) {
            if ((m_low & 0x8000) != (m_high & 0x8000)) {
                if ((m_low & 0x4000) && !(m_high & 0x4000)) { // underflow
                    m_code ^= 0x4000;
                    m_low &= 0x3FFF;
                    m_high |= 0x4000;
                } else {
                    break;
                }
            }
            m_low = quint16(m_low << 1);
            m_high = quint16((m_high << 1) | 1);
            m_code = quint16((m_code << 1) | m_bits.bit());
        }
        return value;
    }

private:
    BitReader &m_bits;
    quint16 m_high = 0xFFFF;
    quint16 m_low = 0;
    quint16 m_code;
};

} // namespace

void QuantumDecoder::Model::init(int start, int count)
{
    shiftsLeft = 4;
    entries = count;
    for (int i = 0; i <= count; ++i) {
        symbols[size_t(i)].symbol = quint16(start + i);
        symbols[size_t(i)].cumFreq = quint16(count - i);
    }
}

void QuantumDecoder::Model::update()
{
    if (--shiftsLeft) {
        for (int i = entries - 1; i >= 0; --i) {
            symbols[size_t(i)].cumFreq >>= 1;
            if (symbols[size_t(i)].cumFreq <= symbols[size_t(i + 1)].cumFreq)
                symbols[size_t(i)].cumFreq = quint16(symbols[size_t(i + 1)].cumFreq + 1);
        }
        return;
    }
    shiftsLeft = 50;
    for (int i = 0; i < entries; ++i) { // cumulative into single frequencies, halved
        symbols[size_t(i)].cumFreq = quint16(symbols[size_t(i)].cumFreq - symbols[size_t(i + 1)].cumFreq);
        symbols[size_t(i)].cumFreq++;
        symbols[size_t(i)].cumFreq >>= 1;
    }
    // A selection sort by frequency, decreasing: its (in)stability is part of the format.
    for (int i = 0; i < entries - 1; ++i)
        for (int j = i + 1; j < entries; ++j)
            if (symbols[size_t(i)].cumFreq < symbols[size_t(j)].cumFreq)
                std::swap(symbols[size_t(i)], symbols[size_t(j)]);
    for (int i = entries - 1; i >= 0; --i)
        symbols[size_t(i)].cumFreq = quint16(symbols[size_t(i)].cumFreq + symbols[size_t(i + 1)].cumFreq);
}

QuantumDecoder::QuantumDecoder(int windowBits)
    : m_valid(validWindow(windowBits))
    , m_windowSize(qint64(1) << std::clamp(windowBits, 10, 21)) // an invalid size fails in frame(), never shifts by 64+
{
    const int slotCount = std::clamp(windowBits, 10, 21) * 2;
    for (int i = 0; i < 4; ++i)
        m_literals[i].init(64 * i, 64);
    m_position3.init(0, std::min(slotCount, 24));
    m_position4.init(0, std::min(slotCount, 36));
    m_position.init(0, slotCount);
    m_length.init(0, 27);
    m_selector.init(0, 7);
}

bool QuantumDecoder::frame(const QByteArray &input, int size, QByteArray &out)
{
    const auto damaged = [this] {
        m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
        return false;
    };
    if (!m_valid || size <= 0 || size > kFrameSize)
        return damaged();
    // Keep one window of history (and a frame of slack before dropping it).
    if (m_window.size() > m_windowSize + 2 * kFrameSize)
        m_window.remove(0, m_window.size() - m_windowSize);
    const qsizetype start = m_window.size();
    BitReader bits(input);
    Arithmetic coder(bits);
    while (m_window.size() - start < size) {
        const int selector = coder.symbol(m_selector);
        if (selector < 4) {
            m_window.append(char(coder.symbol(m_literals[selector])));
            continue;
        }
        quint32 offset = 0;
        int length = 0;
        if (selector == 4 || selector == 5) {
            const int slot = coder.symbol(selector == 4 ? m_position3 : m_position4);
            offset = kPositionBase[slot] + bits.bits(kPositionExtra[slot]) + 1;
            length = selector == 4 ? 3 : 4;
        } else if (selector == 6) {
            const int lengthSlot = coder.symbol(m_length);
            length = kLengthBase[lengthSlot] + int(bits.bits(kLengthExtra[lengthSlot])) + 5;
            const int slot = coder.symbol(m_position);
            offset = kPositionBase[slot] + bits.bits(kPositionExtra[slot]) + 1;
        } else {
            return damaged();
        }
        if (offset > m_windowSize || offset > quint32(m_window.size()) || m_window.size() - start + length > size)
            return damaged();
        qsizetype from = m_window.size() - qsizetype(offset);
        for (int k = 0; k < length; ++k)
            m_window.append(m_window[from++]);
        if (bits.overran())
            return damaged();
    }
    out.append(m_window.constData() + start, size);
    return true;
}

} // namespace wplus::archives
