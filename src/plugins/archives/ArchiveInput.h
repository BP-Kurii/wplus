#pragma once

#include <QByteArray>
#include <QString>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>

namespace wplus::archives {

// Reads bytes of the document: (offset, length), thread-safe (EditorAccess::textReader).
using Reader = std::function<QByteArray(qint64, qint64)>;

// Reads [start, end) of a document in blocks, byte by byte or in runs; seeking inside the
// block in hand costs nothing.
class ByteInput
{
public:
    ByteInput(Reader read, qint64 start, qint64 end, qint64 block = 256 * 1024)
        : m_read(std::move(read))
        , m_bufferStart(start)
        , m_end(end)
        , m_block(block)
    {
    }

    int get() // -1 at the end
    {
        if (m_pos == m_buffer.size() && !fill())
            return -1;
        return uchar(m_buffer[m_pos++]);
    }
    // Up to n bytes into out; fewer only at the end.
    qint64 read(char *out, qint64 n)
    {
        qint64 done = 0;
        while (done < n) {
            if (m_pos == m_buffer.size() && !fill())
                break;
            const qint64 take = std::min<qint64>(n - done, m_buffer.size() - m_pos);
            std::memcpy(out + done, m_buffer.constData() + m_pos, size_t(take));
            m_pos += take;
            done += take;
        }
        return done;
    }
    // Never more than is left: a damaged size field (an old LZ4 block of 4 GB) must not
    // allocate more than the input holds.
    QByteArray read(qint64 n)
    {
        n = std::clamp<qint64>(n, 0, std::max<qint64>(m_end - position(), 0));
        QByteArray bytes(qsizetype(n), Qt::Uninitialized);
        bytes.truncate(qsizetype(read(bytes.data(), bytes.size())));
        return bytes;
    }
    qint64 position() const { return m_bufferStart + m_pos; }
    qint64 end() const { return m_end; }
    void seek(qint64 offset)
    {
        if (offset >= m_bufferStart && offset <= m_bufferStart + m_buffer.size()) {
            m_pos = qsizetype(offset - m_bufferStart);
            return;
        }
        m_bufferStart = offset;
        m_buffer.clear();
        m_pos = 0;
    }

private:
    bool fill()
    {
        m_bufferStart += m_buffer.size();
        m_pos = 0;
        m_buffer.clear();
        if (m_bufferStart >= m_end)
            return false;
        m_buffer = m_read(m_bufferStart, std::min(m_block, m_end - m_bufferStart));
        return !m_buffer.isEmpty();
    }

    Reader m_read;
    qint64 m_bufferStart;
    qint64 m_end;
    qint64 m_block;
    QByteArray m_buffer;
    qsizetype m_pos = 0;
};

// CRC-32 (ISO-HDLC, as in ZIP and GZIP).
class Crc32
{
public:
    void add(const char *data, qint64 size)
    {
        static const std::array<quint32, 256> table = [] {
            std::array<quint32, 256> t{};
            for (quint32 i = 0; i < 256; ++i) {
                quint32 c = i;
                for (int k = 0; k < 8; ++k)
                    c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                t[i] = c;
            }
            return t;
        }();
        quint32 c = ~m_value;
        for (qint64 i = 0; i < size; ++i)
            c = table[(c ^ uchar(data[i])) & 0xFF] ^ (c >> 8);
        m_value = ~c;
    }
    quint32 value() const { return m_value; }

private:
    quint32 m_value = 0;
};

// Compressed data decoded piece by piece (Inflate, LZMA, BZIP2, ...).
class Decoder
{
public:
    virtual ~Decoder() = default;
    // Up to `max` decoded bytes: the number (> 0), 0 at the end of the stream, -1 on an error.
    virtual qint64 read(char *out, qint64 max) = 0;
    // Whether the stream ended as it should (not merely the input).
    virtual bool finished() const = 0;
    virtual QString error() const = 0;

    // Exactly `n` bytes; false if there are fewer or on an error.
    bool readExactly(char *out, qint64 n)
    {
        for (qint64 got = 0; got < n;) {
            const qint64 k = read(out + got, n - got);
            if (k <= 0)
                return false;
            got += k;
        }
        return true;
    }
    // Decodes up to `n` bytes and drops them: how many there were (fewer at the end), -1 on an
    // error. `stop` is checked between pieces (cancelling).
    template <typename Stop>
    qint64 skip(qint64 n, const Stop &stop)
    {
        char buffer[16384];
        qint64 done = 0;
        while (done < n && !stop()) {
            const qint64 k = read(buffer, std::min<qint64>(n - done, qint64(sizeof buffer)));
            if (k < 0)
                return -1;
            if (k == 0)
                break;
            done += k;
        }
        return done;
    }
};

// Little-endian numbers in a byte array (0 beyond its end).
inline quint64 le(const QByteArray &bytes, qsizetype at, int size)
{
    quint64 value = 0;
    for (int i = size - 1; i >= 0; --i)
        value = (value << 8) | (at + i < bytes.size() && at + i >= 0 ? uchar(bytes[at + i]) : 0);
    return value;
}

// Names: UTF-8 when the bytes are valid UTF-8, else code page 437 (old ZIP, RAR, CAB names).
QString decodeName(const QByteArray &bytes, bool utf8Flag = false);

} // namespace wplus::archives
