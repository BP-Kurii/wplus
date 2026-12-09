#pragma once

#include "ArchiveInput.h"

#include <vector>

namespace wplus::archives {

// One raw LZ4 block appended to `window` (whose end is the history matches copy from), at most
// `maxOutput` new bytes. False if the block is damaged.
bool decodeLz4Block(const char *data, qsizetype size, std::vector<char> &window, size_t maxOutput);

// XXH32 (seed 0), the checksums of LZ4 frames.
class Xxh32
{
public:
    void add(const char *data, qint64 size);
    quint32 value() const;
    static quint32 of(const char *data, qint64 size);

private:
    void stripe(const uchar *p);

    std::array<quint32, 4> m_acc{};
    bool m_started = false;
    uchar m_pending[16];
    int m_pendingSize = 0;
    quint64 m_total = 0;
};

// LZ4 as NSISBI installers store it: no LZ4 frame, but chunks of "compressed size
// (16 bits, little-endian), a raw LZ4 block", up to 64 KB output each, ended by the size 0.
// Matches reach back into the chunks before (64 KB of history), as with LZ4's streaming mode.
// Read from NSISBI 3.08's makensis output (make_nsis_samples.py); no frame format, no checksums.
class Lz4ChunkDecoder : public Decoder
{
public:
    explicit Lz4ChunkDecoder(ByteInput &input);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_ended && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool chunk(); // false at the end mark (m_ended) or on an error
    bool fail();

    ByteInput &m_in;
    std::vector<char> m_window; // decoded bytes: the history matches copy from, then new ones
    size_t m_delivered = 0;     // of m_window, handed out
    bool m_ended = false;
    QString m_error;
};

// .lz4 files (the LZ4 frame format): frames one after another, skippable frames,
// linked or independent blocks up to 4 MB, stored blocks, block and content checksums (XXH32),
// and the legacy format of old lz4 programs (8 MB blocks, no checksums). Dictionaries are refused.
class Lz4FrameDecoder : public Decoder
{
public:
    explicit Lz4FrameDecoder(ByteInput &input);
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_ended && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool frameHeader(); // false at the end of the input (m_ended) or on an error
    bool block();       // false on an error; the end of a frame clears m_inFrame
    bool fail(const QString &error = {});

    ByteInput &m_in;
    std::vector<char> m_window;
    size_t m_delivered = 0;
    size_t m_blockMax = 0;
    bool m_inFrame = false;
    bool m_legacy = false;
    bool m_blockChecksum = false;
    bool m_contentChecksum = false;
    bool m_independent = false;
    bool m_started = false;
    bool m_ended = false;
    qint64 m_contentSize = -1;
    quint64 m_frameOutput = 0;
    Xxh32 m_hash;
    QString m_error;
};

// The content size the frame headers of an .lz4 file give (all frames), or -1 if one has none.
qint64 lz4ContentSize(const Reader &read, qint64 size);

} // namespace wplus::archives
