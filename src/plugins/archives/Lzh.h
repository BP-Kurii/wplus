#pragma once

#include "ArchiveInput.h"

#include <array>
#include <vector>

// LHA's static Huffman compression (-lh4- to -lh7-, also ARJ's methods 1 to 3) and ARJ's method 4
//: our own decoders, written from the published descriptions of the formats (LHA's
// ar002, the ARJ technical notes), no foreign code.
namespace wplus::archives {

// Reads bits from the most significant end of each byte; zeros after the input's end (the
// decoders stop at the known size).
class MsbBits
{
public:
    explicit MsbBits(ByteInput &in)
        : m_in(in)
    {
    }
    // The next `n` bits (n <= 16) without consuming them.
    quint32 peek(int n)
    {
        fill(n);
        return quint32(m_buffer >> (m_count - n)) & ((1u << n) - 1);
    }
    void drop(int n)
    {
        fill(n);
        m_count -= n;
    }
    quint32 get(int n)
    {
        if (n == 0)
            return 0;
        const quint32 value = peek(n);
        m_count -= n;
        return value;
    }
    bool pastEnd() const { return m_zeros > 4; } // read clearly beyond the data

private:
    void fill(int n)
    {
        while (m_count < n) {
            const int c = m_in.get();
            if (c < 0)
                ++m_zeros;
            m_buffer = (m_buffer << 8) | quint64(c < 0 ? 0 : c);
            m_count += 8;
        }
    }

    ByteInput &m_in;
    quint64 m_buffer = 0;
    int m_count = 0;
    int m_zeros = 0;
};

// A canonical Huffman code from lengths (shorter codes first, equal lengths in symbol order),
// as LHA's make_table builds it; a code of one symbol with length 0 takes no bits.
class LzhCode
{
public:
    // False for lengths that make no prefix code.
    bool build(const std::vector<quint8> &lengths);
    void single(int symbol);
    int decode(MsbBits &bits) const; // -1: not a code

private:
    static constexpr int kFast = 10;
    std::vector<quint16> m_fast;           // symbol << 5 | length; 0: longer code
    std::array<quint16, 17> m_count{};     // codes of each length
    std::vector<quint16> m_symbols;        // in code order
    int m_single = -1;
};

class LzhDecoder : public Decoder
{
public:
    // `dictionaryBits`: 12 (lh4), 13 (lh5), 15 (lh6), 16 (lh7 and ARJ 1-3); `size`: what it puts out.
    LzhDecoder(ByteInput &input, int dictionaryBits, qint64 size);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_left == 0 && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool readBlock();
    bool readPtLengths(LzhCode &code, int count, int bits, int special);
    bool readCharLengths();
    qint64 fail();

    MsbBits m_bits;
    int m_positionCodes; // NP
    int m_positionBits;  // PBIT
    std::vector<char> m_window;
    quint32 m_mask;
    quint32 m_at = 0; // where the next byte goes in the window (wraps)
    qint64 m_written = 0;
    qint64 m_left;
    int m_copyLeft = 0;
    quint32 m_copyFrom = 0;
    quint32 m_blockLeft = 0;
    LzhCode m_pt;
    LzhCode m_char;
    LzhCode m_position;
    QString m_error;
};

// ARJ's method 4 ("fastest"): lengths and distances in a simple variable-length code.
class ArjFastestDecoder : public Decoder
{
public:
    ArjFastestDecoder(ByteInput &input, qint64 size);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_left == 0 && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    int number(int start, int stop);

    MsbBits m_bits;
    std::vector<char> m_window;
    quint32 m_at = 0; // where the next byte goes in the window (wraps)
    qint64 m_written = 0;
    qint64 m_left;
    int m_copyLeft = 0;
    quint32 m_copyFrom = 0;
    QString m_error;
};

// The oldest LHA/LArc methods: -lh1- (LHarc 1.x: LZSS over 4 KB with an adaptive
// Huffman code for bytes and lengths, the upper 6 bits of distances in a fixed code), -lzs- (LArc:
// LZSS over 2 KB, a flag bit before each item) and -lz5- (LArc/LHarc: LZSS over 4 KB, a flag byte
// for eight items, the window filled with patterns at the start).
class LzhOldDecoder : public Decoder
{
public:
    enum class Kind : quint8 { Lh1 = 1, Lzs = 2, Lz5 = 3 };
    LzhOldDecoder(ByteInput &input, Kind kind, qint64 size);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_left == 0 && m_error.isEmpty(); }
    QString error() const override { return m_error; }

    static constexpr int kCodes = 314;            // lh1: 256 bytes and lengths 3 to 60
    static constexpr int kNodes = 2 * kCodes - 1; // the tree's nodes; the root is the last

private:
    bool next(); // reads the next byte or match; false: damaged
    void startTree();
    int decodeCode();
    void update(int code);
    void rebuild();

    MsbBits m_bits;
    Kind m_kind;
    quint32 m_mask;
    std::vector<char> m_window;
    quint32 m_at;
    qint64 m_left;
    int m_copyLeft = 0;
    quint32 m_copyFrom = 0;
    int m_flags = 0; // lz5: the flag byte's bits not used yet (with a stop bit above them)
    char m_literal = 0;
    bool m_hasLiteral = false;
    // lh1's tree: frequencies (one more as a sentinel), children (>= kNodes: a leaf, code + kNodes)
    // and parents (of nodes and, from kNodes on, of leaves).
    std::array<quint16, kNodes + 1> m_freq{};
    std::array<int, kNodes> m_son{};
    std::array<int, kNodes + kCodes> m_parent{};
    std::array<quint8, 256> m_upper{};  // lh1: the next 8 bits to the upper 6 bits of a distance
    std::array<quint8, 64> m_upperLength{};
    QString m_error;
};

// CRC-16 as LHA keeps it (ARC: polynomial 0xA001, reflected, starting at 0).
class Crc16
{
public:
    void add(const char *data, qint64 size);
    quint16 value() const { return m_value; }

private:
    quint16 m_value = 0;
};

} // namespace wplus::archives
