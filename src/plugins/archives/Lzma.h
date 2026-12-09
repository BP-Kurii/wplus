#pragma once

#include "ArchiveInput.h"

#include <memory>
#include <vector>

namespace wplus::archives {

// LZMA and LZMA2 decoders of our own (7z, XZ, NSIS), read piece by piece. The dictionary grows
// with the data up to its size, so a small stream with a large dictionary (a 7z header) takes
// little memory.
class LzmaDecoder : public Decoder
{
public:
    // LZMA: the properties byte (lc, lp, pb) and the dictionary size; `size` is the unpacked
    // size, -1 when unknown (the stream ends with an end marker).
    LzmaDecoder(ByteInput &input, int properties, quint32 dictionary, qint64 size = -1);
    // LZMA2: the dictionary byte of its properties.
    LzmaDecoder(ByteInput &input, int dictionaryProperty);
    // LZMA with the 5 property bytes first (NSIS, .lzma files: the size after them).
    static std::unique_ptr<LzmaDecoder> withProperties(ByteInput &input, qint64 size = -1);

    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_state == State::Done; }
    QString error() const override { return m_error; }

private:
    enum class State { Lzma2Chunk, Stored, Symbols, Done, Failed };

    bool setProperties(int properties);
    void resetState();
    bool startRange();
    int bit(quint16 &probability);
    quint32 directBits(int count);
    quint32 tree(quint16 *probabilities, int bits);
    quint32 reverseTree(quint16 *probabilities, int bits);
    quint32 length(quint16 *decoder, int posState);
    bool symbol(); // decodes one literal or match into the window
    bool lzma2Chunk();
    qint64 fail();
    void put(char byte)
    {
        if (m_pos == m_window.size()) {
            if (m_window.size() < m_dictionary) {
                m_window.resize(std::min<size_t>(m_dictionary, std::max<size_t>(m_window.size() * 2, 1 << 16)));
            } else {
                m_pos = 0;
                m_full = true;
            }
        }
        m_window[m_pos++] = byte;
        ++m_total;
    }
    char back(quint32 distance) const // distance >= 1
    {
        return m_window[m_pos >= distance ? m_pos - distance : m_pos + m_window.size() - distance];
    }

    ByteInput &m_in;
    bool m_lzma2 = false;
    State m_state = State::Symbols;
    // window
    std::vector<char> m_window;
    size_t m_pos = 0;
    bool m_full = false;
    size_t m_dictionary = 0;
    qint64 m_total = 0;
    qint64 m_left = -1; // of the stream (LZMA) or chunk (LZMA2); -1: unknown
    // range decoder
    quint32 m_range = 0;
    quint32 m_code = 0;
    bool m_inputEnded = false;
    // model
    int m_lc = 0, m_lp = 0, m_pb = 0;
    std::vector<quint16> m_probabilities;
    int m_stateIndex = 0;
    quint32 m_reps[4]{};
    qint64 m_copyLength = 0;
    bool m_needProperties = true; // LZMA2: until the first chunk sets them
    QString m_error;
};

// The x86 branch filter (BCJ) undone: call addresses back to relative ones (7z, XZ, NSIS).
class X86Filter : public Decoder
{
public:
    explicit X86Filter(std::unique_ptr<Decoder> inner);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_inner->finished(); }
    QString error() const override { return m_inner->error(); }

private:
    std::unique_ptr<Decoder> m_inner;
    std::vector<char> m_buffer; // decoded, [m_ready, m_filled) not yet converted
    size_t m_done = 0;          // converted bytes not handed out yet start here
    size_t m_ready = 0;
    size_t m_filled = 0;
    quint32 m_ip = 0;
    quint32 m_state = 0;
    bool m_end = false;
};

// An .xz file: streams of blocks (LZMA2, also after the x86 filter), each checked against its
// CRC-32 or CRC-64 (SHA-256 is not checked).
class XzStream : public Decoder
{
public:
    XzStream(Reader read, qint64 size);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_done; }
    QString error() const override { return m_error; }
    qint64 compressedPosition() const { return m_in.position(); }

private:
    bool streamHeader();
    bool blockHeader(); // false: error, or the index came (m_block empty)
    bool blockEnd();
    bool index();
    qint64 fail(const QString &error);

    ByteInput m_in;
    std::unique_ptr<Decoder> m_block;
    int m_check = 0;
    qint64 m_blockStart = 0;
    quint64 m_crc64 = 0;
    Crc32 m_crc32;
    bool m_done = false;
    bool m_inStream = false;
    QString m_error;
};

} // namespace wplus::archives
