#pragma once

#include <QByteArray>
#include <QString>

#include <array>
#include <vector>

// LZX as in CAB files (and the MSI packages that carry them): our own decoder.
// The stream is cut into frames of 32 KB output, one per CAB data block; the decoder keeps the
// window, the trees, the repeated offsets and the open block from frame to frame. Verbatim,
// aligned-offset and uncompressed blocks, matches across frames, and the x86 call translation
// (E8) of the first 32768 frames. Windows of 2^15 to 2^21 bytes.
namespace wplus::archives {

class LzxDecoder
{
public:
    explicit LzxDecoder(int windowBits);
    static bool validWindow(int windowBits) { return windowBits >= 15 && windowBits <= 21; }

    // Decodes the next frame from `input` (the data block's packed bytes) to `size` bytes,
    // appended to `out`. False on damaged data (error()).
    bool frame(const QByteArray &input, int size, QByteArray &out);
    QString error() const { return m_error; }

private:
    // A canonical Huffman code, MSB first, looked up by its longest code's bits.
    struct Tree
    {
        std::vector<quint8> lengths;
        std::vector<quint16> table; // symbol << 5 | length; 0xFFFF: no code
        int bits = 0;
        bool build();
    };
    class Bits;

    bool blockHeader(Bits &bits);
    bool readLengths(Bits &bits, Tree &tree, int first, int last);
    int symbol(Bits &bits, const Tree &tree);
    bool fail();

    int m_windowBits;
    std::vector<char> m_window;
    quint64 m_total = 0;      // bytes decoded since the start
    quint64 m_frameStart = 0; // where the next frame's output starts (matches may run past a frame)
    quint32 m_frames = 0;
    bool m_started = false;   // the stream header (E8 file size) was read
    qint32 m_intelSize = 0;
    int m_blockType = 0;      // 0: none yet
    quint32 m_blockLength = 0;
    quint32 m_blockLeft = 0;
    bool m_padding = false;   // an odd uncompressed block ended: a byte to skip first
    std::array<quint32, 3> m_repeat{1, 1, 1};
    Tree m_main;
    Tree m_length;
    Tree m_aligned;
    QString m_error;
};

} // namespace wplus::archives
