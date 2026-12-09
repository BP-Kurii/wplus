#include "Lz4.h"

#include <QCoreApplication>

#include <cstring>

namespace wplus::archives {

namespace {
constexpr size_t kHistory = 64 * 1024;
constexpr size_t kChunkOutput = 64 * 1024;           // NSISBI writes at most 65261 bytes per chunk
constexpr size_t kLegacyBlock = 8 * 1024 * 1024;      // the legacy format's blocks
constexpr quint32 kFrameMagic = 0x184D2204;
constexpr quint32 kLegacyMagic = 0x184C2102;

constexpr quint32 P1 = 2654435761U, P2 = 2246822519U, P3 = 3266489917U, P4 = 668265263U, P5 = 374761393U;

quint32 rotl(quint32 x, int r)
{
    return (x << r) | (x >> (32 - r));
}

quint32 read32(const uchar *p)
{
    return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
}

quint32 round32(quint32 acc, quint32 input)
{
    return rotl(acc + input * P2, 13) * P1;
}

bool isSkippable(quint32 magic)
{
    return (magic & 0xFFFFFFF0U) == 0x184D2A50U;
}

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}
} // namespace

bool decodeLz4Block(const char *data, qsizetype size, std::vector<char> &window, size_t maxOutput)
{
    const auto *p = reinterpret_cast<const uchar *>(data);
    const qsizetype end = size;
    const size_t start = window.size();
    qsizetype at = 0;
    const auto length = [&](size_t base, size_t &value) {
        value = base;
        if (base != 15)
            return true;
        for (;;) {
            if (at >= end)
                return false;
            const uchar b = p[at++];
            value += b;
            if (b != 255)
                return true;
        }
    };
    while (at < end) {
        const uchar token = p[at++];
        size_t literals = 0;
        if (!length(token >> 4, literals) || at + qsizetype(literals) > end || window.size() - start + literals > maxOutput)
            return false;
        window.insert(window.end(), data + at, data + at + literals);
        at += qsizetype(literals);
        if (at == end) // the last sequence has only literals
            break;
        if (at + 2 > end)
            return false;
        const size_t offset = size_t(p[at]) | (size_t(p[at + 1]) << 8);
        at += 2;
        size_t match = 0;
        if (!length(token & 15, match))
            return false;
        match += 4;
        if (offset == 0 || offset > window.size() || window.size() - start + match > maxOutput)
            return false;
        size_t from = window.size() - offset;
        for (size_t k = 0; k < match; ++k)
            window.push_back(window[from++]);
    }
    return window.size() - start <= maxOutput;
}

// ---------------------------------------------------------------- XXH32

void Xxh32::stripe(const uchar *p)
{
    if (!m_started) {
        m_acc = {P1 + P2, P2, 0, 0U - P1};
        m_started = true;
    }
    for (int i = 0; i < 4; ++i)
        m_acc[size_t(i)] = round32(m_acc[size_t(i)], read32(p + 4 * i));
}

void Xxh32::add(const char *data, qint64 size)
{
    const auto *p = reinterpret_cast<const uchar *>(data);
    m_total += quint64(size);
    if (m_pendingSize > 0) {
        const int take = int(std::min<qint64>(size, 16 - m_pendingSize));
        std::memcpy(m_pending + m_pendingSize, p, size_t(take));
        m_pendingSize += take;
        p += take;
        size -= take;
        if (m_pendingSize < 16)
            return;
        stripe(m_pending);
        m_pendingSize = 0;
    }
    for (; size >= 16; p += 16, size -= 16)
        stripe(p);
    std::memcpy(m_pending, p, size_t(size));
    m_pendingSize = int(size);
}

quint32 Xxh32::value() const
{
    quint32 h = m_started ? rotl(m_acc[0], 1) + rotl(m_acc[1], 7) + rotl(m_acc[2], 12) + rotl(m_acc[3], 18) : P5;
    h += quint32(m_total);
    int i = 0;
    for (; i + 4 <= m_pendingSize; i += 4)
        h = rotl(h + read32(m_pending + i) * P3, 17) * P4;
    for (; i < m_pendingSize; ++i)
        h = rotl(h + m_pending[i] * P5, 11) * P1;
    h ^= h >> 15;
    h *= P2;
    h ^= h >> 13;
    h *= P3;
    h ^= h >> 16;
    return h;
}

quint32 Xxh32::of(const char *data, qint64 size)
{
    Xxh32 hash;
    hash.add(data, size);
    return hash.value();
}

// ---------------------------------------------------------------- NSISBI chunks

Lz4ChunkDecoder::Lz4ChunkDecoder(ByteInput &input)
    : m_in(input)
{
}

bool Lz4ChunkDecoder::fail()
{
    if (m_error.isEmpty())
        m_error = damaged();
    return false;
}

bool Lz4ChunkDecoder::chunk()
{
    // Keep 64 KB of history; drop the rest once handed out.
    if (m_window.size() > 2 * kHistory + kChunkOutput) {
        const size_t drop = m_window.size() - kHistory;
        m_window.erase(m_window.begin(), m_window.begin() + qsizetype(drop));
        m_delivered -= drop;
    }
    const QByteArray head = m_in.read(2);
    if (head.size() < 2)
        return fail();
    const qint64 size = qint64(le(head, 0, 2));
    if (size == 0) {
        m_ended = true;
        return false;
    }
    const QByteArray data = m_in.read(size);
    if (data.size() < size || !decodeLz4Block(data.constData(), data.size(), m_window, kChunkOutput))
        return fail();
    return true;
}

qint64 Lz4ChunkDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    for (;;) {
        if (m_delivered < m_window.size()) {
            const qint64 n = std::min<qint64>(max, qint64(m_window.size() - m_delivered));
            std::memcpy(out, m_window.data() + m_delivered, size_t(n));
            m_delivered += size_t(n);
            return n;
        }
        if (m_ended)
            return 0;
        if (!chunk())
            return m_error.isEmpty() ? 0 : -1;
    }
}

// ---------------------------------------------------------------- frames

Lz4FrameDecoder::Lz4FrameDecoder(ByteInput &input)
    : m_in(input)
{
}

bool Lz4FrameDecoder::fail(const QString &error)
{
    if (m_error.isEmpty())
        m_error = error.isEmpty() ? damaged() : error;
    return false;
}

bool Lz4FrameDecoder::frameHeader()
{
    for (;;) {
        const QByteArray magic = m_in.read(4);
        if (magic.isEmpty() && m_started) {
            m_ended = true;
            return false;
        }
        if (magic.size() < 4)
            return fail();
        const quint32 value = quint32(le(magic, 0, 4));
        if (isSkippable(value)) {
            const QByteArray size = m_in.read(4);
            if (size.size() < 4)
                return fail();
            const qint64 skip = qint64(le(size, 0, 4));
            if (m_in.position() + skip > m_in.end())
                return fail();
            m_in.seek(m_in.position() + skip);
            continue;
        }
        m_started = true;
        m_frameOutput = 0;
        m_hash = Xxh32();
        if (value == kLegacyMagic) {
            m_legacy = true;
            m_blockMax = kLegacyBlock;
            m_blockChecksum = m_contentChecksum = false;
            m_contentSize = -1;
            m_independent = true;
            m_inFrame = true;
            return true;
        }
        if (value != kFrameMagic)
            return fail();
        m_legacy = false;
        QByteArray descriptor = m_in.read(2);
        if (descriptor.size() < 2)
            return fail();
        const uchar flags = uchar(descriptor[0]);
        const uchar bd = uchar(descriptor[1]);
        const int blockId = (bd >> 4) & 7;
        if ((flags >> 6) != 1 || (flags & 2) || (bd & 0x8F) || blockId < 4)
            return fail();
        if (flags & 1)
            return fail(QCoreApplication::translate("wplus::archives", "The LZ4 frame needs a dictionary."));
        m_independent = flags & 0x20;
        m_blockChecksum = flags & 0x10;
        m_contentChecksum = flags & 0x04;
        m_blockMax = size_t(1) << (2 * blockId + 8);
        m_contentSize = -1;
        if (flags & 0x08) {
            const QByteArray size = m_in.read(8);
            if (size.size() < 8)
                return fail();
            descriptor += size;
            m_contentSize = qint64(le(size, 0, 8));
            if (m_contentSize < 0)
                return fail();
        }
        const QByteArray check = m_in.read(1);
        if (check.size() < 1 || uchar(check[0]) != uchar(Xxh32::of(descriptor.constData(), descriptor.size()) >> 8))
            return fail();
        m_inFrame = true;
        return true;
    }
}

bool Lz4FrameDecoder::block()
{
    // Keep 64 KB of history (linked blocks); everything before was handed out.
    if (m_delivered > kHistory) {
        const size_t drop = m_delivered - kHistory;
        m_window.erase(m_window.begin(), m_window.begin() + qsizetype(drop));
        m_delivered -= drop;
    }
    const auto endOfFrame = [&] {
        m_inFrame = false;
        if (m_contentSize >= 0 && m_frameOutput != quint64(m_contentSize))
            return fail();
        return true;
    };
    if (m_legacy) {
        const qint64 before = m_in.position();
        const QByteArray head = m_in.read(4);
        if (head.isEmpty())
            return endOfFrame();
        if (head.size() < 4)
            return fail();
        const quint32 size = quint32(le(head, 0, 4));
        if (size == kLegacyMagic || size == kFrameMagic || isSkippable(size)) { // the next frame
            m_in.seek(before);
            return endOfFrame();
        }
        const QByteArray data = m_in.read(size);
        if (data.size() < qsizetype(size))
            return fail();
        const size_t start = m_window.size();
        if (!decodeLz4Block(data.constData(), data.size(), m_window, kLegacyBlock))
            return fail();
        m_frameOutput += m_window.size() - start;
        return true;
    }
    const QByteArray head = m_in.read(4);
    if (head.size() < 4)
        return fail();
    const quint32 word = quint32(le(head, 0, 4));
    if (word == 0) { // the end mark, then the content checksum
        if (m_contentChecksum) {
            const QByteArray sum = m_in.read(4);
            if (sum.size() < 4)
                return fail();
            if (quint32(le(sum, 0, 4)) != m_hash.value())
                return fail(QCoreApplication::translate("wplus::archives", "The checksum does not match."));
        }
        return endOfFrame();
    }
    const bool stored = word & 0x80000000U;
    const qint64 size = qint64(word & 0x7FFFFFFFU);
    if (size_t(size) > m_blockMax)
        return fail();
    const QByteArray data = m_in.read(size);
    if (data.size() < size)
        return fail();
    if (m_blockChecksum) {
        const QByteArray sum = m_in.read(4);
        if (sum.size() < 4)
            return fail();
        if (quint32(le(sum, 0, 4)) != Xxh32::of(data.constData(), data.size()))
            return fail(QCoreApplication::translate("wplus::archives", "The checksum does not match."));
    }
    const size_t start = m_window.size();
    if (stored)
        m_window.insert(m_window.end(), data.constData(), data.constData() + data.size());
    else if (!decodeLz4Block(data.constData(), data.size(), m_window, m_blockMax))
        return fail();
    const size_t produced = m_window.size() - start;
    m_frameOutput += produced;
    if (m_contentSize >= 0 && m_frameOutput > quint64(m_contentSize))
        return fail();
    if (m_contentChecksum)
        m_hash.add(m_window.data() + start, qint64(produced));
    return true;
}

qint64 Lz4FrameDecoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    for (;;) {
        if (m_delivered < m_window.size()) {
            const qint64 n = std::min<qint64>(max, qint64(m_window.size() - m_delivered));
            std::memcpy(out, m_window.data() + m_delivered, size_t(n));
            m_delivered += size_t(n);
            return n;
        }
        if (m_ended)
            return 0;
        if (!m_inFrame) {
            if (!frameHeader())
                return m_error.isEmpty() ? 0 : -1;
            // A new frame: its matches never reach into the frame before.
            m_window.clear();
            m_delivered = 0;
            continue;
        }
        if (!block())
            return -1;
    }
}

qint64 lz4ContentSize(const Reader &read, qint64 size)
{
    qint64 total = 0;
    bool any = false;
    for (qint64 at = 0; at < size;) {
        const QByteArray head = read(at, 4);
        if (head.size() < 4)
            return -1;
        const quint32 magic = quint32(le(head, 0, 4));
        if (isSkippable(magic)) {
            const QByteArray skip = read(at + 4, 4);
            if (skip.size() < 4)
                return -1;
            at += 8 + qint64(le(skip, 0, 4));
            continue;
        }
        if (magic != kFrameMagic)
            return -1;
        const QByteArray descriptor = read(at + 4, 10);
        if (descriptor.size() < 3)
            return -1;
        const uchar flags = uchar(descriptor[0]);
        if (!(flags & 0x08) || descriptor.size() < 10)
            return -1; // no content size
        total += qint64(le(descriptor, 2, 8));
        any = true;
        at += 4 + 2 + 8 + ((flags & 1) ? 4 : 0) + 1;
        for (;;) { // skip the blocks
            const QByteArray word = read(at, 4);
            if (word.size() < 4)
                return -1;
            const quint32 value = quint32(le(word, 0, 4));
            at += 4;
            if (value == 0)
                break;
            at += qint64(value & 0x7FFFFFFFU) + ((flags & 0x10) ? 4 : 0);
        }
        at += (flags & 0x04) ? 4 : 0;
    }
    return any ? total : -1;
}

} // namespace wplus::archives
