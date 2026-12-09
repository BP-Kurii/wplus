#pragma once

#include "ArchiveInput.h"

#include <array>
#include <memory>
#include <vector>

namespace wplus::archives {

// A Deflate decoder (RFC 1951) of our own: stored, fixed and dynamic Huffman blocks, read
// piece by piece, so a huge .tar.gz never has to fit into memory. Literal and length codes of
// up to 9 bits are looked up in one step, longer ones bit by bit.
class Inflate : public Decoder
{
public:
    explicit Inflate(ByteInput &input);

    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_state == State::Done; }
    QString error() const override { return m_error; }
    // After the end: where the input after the stream starts (the rest of its last byte skipped).
    qint64 inputPosition() const { return m_in.position() - m_bitCount / 8; }
    // A new stream at the input's position that may refer to what came before (CAB's MSZIP:
    // each block a stream of its own, the window carried over).
    void restart()
    {
        m_bitBuffer = 0;
        m_bitCount = 0;
        m_state = State::BlockHeader;
        m_last = false;
        m_storedLeft = 0;
        m_copyLength = 0;
        m_error.clear();
    }

    struct Huffman
    {
        std::array<quint16, 16> count{};
        std::vector<quint16> symbols;
        std::array<quint16, 512> fast{}; // bit-reversed code of <= 9 bits: (symbol << 4) | length
        bool build(const quint8 *lengths, int n);
    };

private:
    enum class State { BlockHeader, Stored, Codes, Done, Failed };

    bool need(int bits);
    quint32 take(int bits);
    int decode(const Huffman &table);
    bool blockHeader();
    bool dynamicTables();
    qint64 fail(const QString &error);
    void put(char byte)
    {
        m_window[m_windowPos++ & kWindowMask] = byte;
        ++m_total;
    }

    static constexpr quint32 kWindowMask = 32768 - 1;

    ByteInput &m_in;
    quint64 m_bitBuffer = 0;
    int m_bitCount = 0;
    State m_state = State::BlockHeader;
    bool m_last = false;
    qint64 m_storedLeft = 0;
    Huffman m_literals;
    Huffman m_distances;
    std::vector<char> m_window = std::vector<char>(32768);
    quint32 m_windowPos = 0;
    qint64 m_total = 0;
    int m_copyLength = 0;
    int m_copyDistance = 0;
    QString m_error;
};

// A .gz file: one or more members, each checked against its CRC-32 and size.
class GzipStream : public Decoder
{
public:
    GzipStream(Reader read, qint64 size);
    // Reads the first member's header; false (error()) if it is none.
    bool open();
    // Up to `max` bytes of the content: > 0, 0 at the end, -1 on an error (error()).
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_done; }
    QString error() const override { return m_error; }
    QString name() const { return m_name; }          // the original file name, if stored
    quint32 modified() const { return m_modified; }  // Unix time, 0: none
    qint64 compressedPosition() const { return m_in.position(); }
    qint64 compressedSize() const { return m_in.end(); }

private:
    bool header(); // at a member's start
    bool trailer();

    ByteInput m_in;
    std::unique_ptr<Inflate> m_inflate;
    Crc32 m_crc;
    quint32 m_memberSize = 0;
    QString m_name;
    quint32 m_modified = 0;
    QString m_error;
    bool m_done = false;
};

} // namespace wplus::archives
