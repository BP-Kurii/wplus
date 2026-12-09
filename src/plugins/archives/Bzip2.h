#pragma once

#include "ArchiveInput.h"

#include <array>
#include <vector>

namespace wplus::archives {

// A BZIP2 decoder of our own, block by block (at most 900 KB each), read piece by piece.
// `nsis`: NSIS's variant without the stream header, with one-byte block signatures (0x31,
// end 0x17) and no checksums. Randomised blocks (written by bzip2 before 0.9.5) are refused.
class Bzip2Decoder : public Decoder
{
public:
    explicit Bzip2Decoder(ByteInput &input, bool nsis = false);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_state == State::Done; }
    QString error() const override { return m_error; }

private:
    enum class State { StreamHeader, BlockHeader, Output, Done, Failed };

    bool need(int bits);
    quint32 bits(int count);
    bool streamHeader();
    int blockHeader(); // 1: a block is ready, 0: the end of the stream, -1: error
    bool readBlock();
    qint64 fail(const QString &error = {});

    ByteInput &m_in;
    bool m_nsis = false;
    State m_state = State::StreamHeader;
    quint64 m_bitBuffer = 0;
    int m_bitCount = 0;
    int m_blockSize = 9; // in 100 KB
    // the block
    std::vector<quint32> m_tt; // low byte: the symbol, the rest: the next position
    quint32 m_length = 0;      // symbols in the block
    quint32 m_origin = 0;
    quint32 m_used = 0;        // symbols taken from the block
    quint32 m_position = 0;
    // run-length decoding of the output
    int m_last = -1;
    int m_run = 0;
    int m_repeat = 0;
    // checksums (big-endian CRC-32)
    quint32 m_blockCrc = 0;
    quint32 m_expectedBlockCrc = 0;
    quint32 m_streamCrc = 0;
    QString m_error;
};

} // namespace wplus::archives
