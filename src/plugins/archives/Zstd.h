#pragma once

#include "ArchiveInput.h"

#include <array>
#include <vector>

// Zstandard (RFC 8878): our own decoder for .zst files and the TAR inside them.
// Frames one after another, skippable frames, raw/RLE/compressed blocks, Huffman-coded literals,
// FSE-coded sequences and the XXH64 content checksum. Frames that need a dictionary are refused.
namespace wplus::archives {

// XXH64 (seed 0), the checksum of Zstandard frames.
class Xxh64
{
public:
    void add(const char *data, qint64 size);
    quint64 value() const;

private:
    void stripe(const uchar *p);

    std::array<quint64, 4> m_acc{};
    bool m_started = false;
    uchar m_pending[32];
    int m_pendingSize = 0;
    quint64 m_total = 0;
};

// A finite state entropy table (FSE): the symbol, the bits to read and the next state's base.
struct FseTable
{
    struct Cell
    {
        quint16 symbol = 0;
        quint8 bits = 0;
        quint16 base = 0;
    };
    int accuracyLog = 0;
    std::vector<Cell> cells;
    bool valid() const { return !cells.empty(); }
};

// Huffman-coded literals: a table indexed by the next `maxBits` bits.
struct HuffmanTable
{
    int maxBits = 0;
    std::vector<quint16> entries; // symbol << 8 | bits
    bool valid() const { return !entries.empty(); }
};

class ZstdDecoder : public Decoder
{
public:
    explicit ZstdDecoder(ByteInput &input);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_ended && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool frameHeader(); // false at the end of the input (m_ended) or on an error
    bool block();
    bool compressedBlock(const QByteArray &data);
    bool literals(const QByteArray &data, qsizetype &at, std::vector<char> &out);
    bool huffmanTable(const QByteArray &data, qsizetype &at);
    bool sequences(const QByteArray &data, qsizetype at, const std::vector<char> &literals);
    bool fail(const QString &error = {});

    ByteInput &m_in;
    std::vector<char> m_window; // decoded bytes: the history the matches copy from, then new ones
    size_t m_delivered = 0;     // of m_window, handed out
    quint64 m_windowSize = 0;
    quint64 m_frameOutput = 0;
    qint64 m_contentSize = -1;
    bool m_checksum = false;
    bool m_started = false; // a frame was seen
    bool m_inFrame = false;
    bool m_lastBlock = false;
    bool m_ended = false;
    Xxh64 m_hash;
    std::array<quint32, 3> m_repeat{1, 4, 8};
    HuffmanTable m_huffman;
    FseTable m_literalLengths;
    FseTable m_offsets;
    FseTable m_matchLengths;
    QString m_error;
};

} // namespace wplus::archives
