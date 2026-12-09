#include "Inflate.h"

#include <QCoreApplication>
#include <QStringDecoder>

namespace wplus::archives {

namespace {

constexpr std::array<quint16, 29> kLengthBase{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<quint8, 29> kLengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<quint16, 30> kDistanceBase{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                                 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                                 6145, 8193, 12289, 16385, 24577};
constexpr std::array<quint8, 30> kDistanceExtra{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}

// Code page 437 for the bytes 0x80..0xFF.
constexpr char16_t kCp437[] =
    u"ÇüéâäàåçêëèïîìÄÅ"
    u"ÉæÆôöòûùÿÖÜ¢£¥₧ƒ"
    u"áíóúñÑªº¿⌐¬½¼¡«»"
    u"░▒▓│┤╡╢╖╕╣║╗╝╜╛┐"
    u"└┴┬├─┼╞╟╚╔╩╦╠═╬╧"
    u"╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀"
    u"αßΓπΣσµτΦΘΩδ∞φε∩"
    u"≡±≥≤⌠⌡÷≈°∙·√ⁿ²■ ";

} // namespace

QString decodeName(const QByteArray &bytes, bool utf8Flag)
{
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = utf8.decode(bytes);
    if (utf8Flag || !utf8.hasError())
        return text;
    text.clear();
    text.reserve(bytes.size());
    for (const char c : bytes)
        text += uchar(c) < 0x80 ? QChar(uchar(c)) : QChar(kCp437[uchar(c) - 0x80]);
    return text;
}

bool Inflate::Huffman::build(const quint8 *lengths, int n)
{
    count.fill(0);
    fast.fill(0);
    for (int i = 0; i < n; ++i)
        ++count[lengths[i]];
    count[0] = 0;
    int left = 1;
    for (int length = 1; length < 16; ++length) {
        left = (left << 1) - count[length];
        if (left < 0)
            return false; // more codes than the lengths allow
    }
    std::array<quint16, 16> offsets{};
    for (int length = 1; length < 15; ++length)
        offsets[length + 1] = quint16(offsets[length] + count[length]);
    symbols.assign(size_t(n), 0);
    for (int i = 0; i < n; ++i)
        if (lengths[i])
            symbols[offsets[lengths[i]]++] = quint16(i);
    // The table for short codes: canonical codes, bit-reversed as they come from the stream.
    int code = 0;
    int index = 0;
    for (int length = 1; length < 16; ++length) {
        for (int k = 0; k < count[length]; ++k, ++code, ++index) {
            if (length > 9)
                continue;
            int reversed = 0;
            for (int b = 0; b < length; ++b)
                reversed |= ((code >> b) & 1) << (length - 1 - b);
            for (int fill = reversed; fill < 512; fill += 1 << length)
                fast[size_t(fill)] = quint16((symbols[size_t(index)] << 4) | length);
        }
        code <<= 1;
    }
    return true;
}

Inflate::Inflate(ByteInput &input)
    : m_in(input)
{
}

bool Inflate::need(int bits)
{
    while (m_bitCount < bits) {
        const int byte = m_in.get();
        if (byte < 0)
            return false;
        m_bitBuffer |= quint64(byte) << m_bitCount;
        m_bitCount += 8;
    }
    return true;
}

quint32 Inflate::take(int bits)
{
    const quint32 value = quint32(m_bitBuffer & ((quint64(1) << bits) - 1));
    m_bitBuffer >>= bits;
    m_bitCount -= bits;
    return value;
}

int Inflate::decode(const Huffman &table)
{
    need(15); // fewer only at the very end of the input
    if (const quint16 entry = table.fast[m_bitBuffer & 511]; entry && (entry & 15) <= m_bitCount) {
        take(entry & 15);
        return entry >> 4;
    }
    int code = 0, first = 0, index = 0;
    for (int length = 1; length < 16 && length <= m_bitCount; ++length) {
        code |= int((m_bitBuffer >> (length - 1)) & 1);
        const int count = table.count[size_t(length)];
        if (code - count < first) {
            take(length);
            return table.symbols[size_t(index + code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

qint64 Inflate::fail(const QString &error)
{
    m_state = State::Failed;
    m_error = error;
    return -1;
}

bool Inflate::blockHeader()
{
    if (!need(3))
        return false;
    m_last = take(1);
    switch (take(2)) {
    case 0: { // stored: the rest of the byte skipped, then LEN and its complement
        take(m_bitCount % 8);
        if (!need(32))
            return false;
        const quint32 length = take(16);
        if ((length ^ take(16)) != 0xFFFF)
            return false;
        m_storedLeft = length;
        m_state = State::Stored;
        return true;
    }
    case 1: {
        std::array<quint8, 288> lengths{};
        std::fill(lengths.begin(), lengths.begin() + 144, quint8(8));
        std::fill(lengths.begin() + 144, lengths.begin() + 256, quint8(9));
        std::fill(lengths.begin() + 256, lengths.begin() + 280, quint8(7));
        std::fill(lengths.begin() + 280, lengths.end(), quint8(8));
        std::array<quint8, 30> distances{};
        distances.fill(5);
        m_literals.build(lengths.data(), 288);
        m_distances.build(distances.data(), 30);
        m_state = State::Codes;
        return true;
    }
    case 2:
        if (!dynamicTables())
            return false;
        m_state = State::Codes;
        return true;
    default:
        return false;
    }
}

bool Inflate::dynamicTables()
{
    if (!need(14))
        return false;
    const int literals = int(take(5)) + 257;
    const int distances = int(take(5)) + 1;
    const int codeLengths = int(take(4)) + 4;
    if (literals > 286 || distances > 30)
        return false;
    static constexpr std::array<quint8, 19> kOrder{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<quint8, 19> lengthLengths{};
    for (int i = 0; i < codeLengths; ++i) {
        if (!need(3))
            return false;
        lengthLengths[kOrder[size_t(i)]] = quint8(take(3));
    }
    Huffman lengthCodes;
    if (!lengthCodes.build(lengthLengths.data(), 19))
        return false;
    std::array<quint8, 320> lengths{};
    for (int i = 0; i < literals + distances;) {
        const int symbol = decode(lengthCodes);
        if (symbol < 0)
            return false;
        if (symbol < 16) {
            lengths[size_t(i++)] = quint8(symbol);
            continue;
        }
        int repeat = 0;
        quint8 value = 0;
        if (symbol == 16) {
            if (i == 0 || !need(2))
                return false;
            value = lengths[size_t(i - 1)];
            repeat = 3 + int(take(2));
        } else if (symbol == 17) {
            if (!need(3))
                return false;
            repeat = 3 + int(take(3));
        } else {
            if (!need(7))
                return false;
            repeat = 11 + int(take(7));
        }
        if (i + repeat > literals + distances)
            return false;
        while (repeat--)
            lengths[size_t(i++)] = value;
    }
    if (lengths[256] == 0)
        return false; // no end-of-block code
    return m_literals.build(lengths.data(), literals) && m_distances.build(lengths.data() + literals, distances);
}

qint64 Inflate::read(char *out, qint64 max)
{
    qint64 done = 0;
    while (done < max) {
        if (m_copyLength > 0) {
            const int run = int(std::min<qint64>(m_copyLength, max - done));
            for (int i = 0; i < run; ++i) {
                const char byte = m_window[(m_windowPos - quint32(m_copyDistance)) & kWindowMask];
                out[done++] = byte;
                put(byte);
            }
            m_copyLength -= run;
            continue;
        }
        switch (m_state) {
        case State::BlockHeader:
            if (m_last) {
                m_state = State::Done;
                return done;
            }
            if (!blockHeader())
                return fail(damaged());
            break;
        case State::Stored: {
            if (m_storedLeft == 0) {
                m_state = State::BlockHeader;
                break;
            }
            // Whole bytes still in the bit buffer first, then straight from the input.
            while (m_storedLeft > 0 && done < max && m_bitCount >= 8) {
                const char byte = char(take(8));
                out[done++] = byte;
                put(byte);
                --m_storedLeft;
            }
            const qint64 run = std::min(m_storedLeft, max - done);
            if (run > 0) {
                const qint64 got = m_in.read(out + done, run);
                if (got < run)
                    return fail(damaged());
                for (qint64 i = 0; i < got; ++i)
                    put(out[done + i]);
                done += got;
                m_storedLeft -= got;
            }
            break;
        }
        case State::Codes: {
            const int symbol = decode(m_literals);
            if (symbol < 0)
                return fail(damaged());
            if (symbol < 256) {
                out[done++] = char(symbol);
                put(char(symbol));
            } else if (symbol == 256) {
                m_state = State::BlockHeader;
            } else {
                const int lengthCode = symbol - 257;
                if (lengthCode >= 29 || !need(kLengthExtra[size_t(lengthCode)]))
                    return fail(damaged());
                const int length = kLengthBase[size_t(lengthCode)] + int(take(kLengthExtra[size_t(lengthCode)]));
                const int distanceCode = decode(m_distances);
                if (distanceCode < 0 || distanceCode >= 30 || !need(kDistanceExtra[size_t(distanceCode)]))
                    return fail(damaged());
                const int distance = kDistanceBase[size_t(distanceCode)] + int(take(kDistanceExtra[size_t(distanceCode)]));
                if (distance > m_total)
                    return fail(damaged()); // before the start of the data
                m_copyLength = length;
                m_copyDistance = distance;
            }
            break;
        }
        case State::Done:
            return done;
        case State::Failed:
            return -1;
        }
    }
    return done;
}

GzipStream::GzipStream(Reader read, qint64 size)
    : m_in(std::move(read), 0, size)
{
}

bool GzipStream::open()
{
    if (!header())
        return false;
    return true;
}

bool GzipStream::header()
{
    const QByteArray fixed = m_in.read(10);
    if (fixed.size() < 10 || uchar(fixed[0]) != 0x1F || uchar(fixed[1]) != 0x8B || fixed[2] != 8) {
        m_error = QCoreApplication::translate("wplus::archives", "This is no GZIP data.");
        return false;
    }
    const int flags = uchar(fixed[3]);
    const auto zeroTerminated = [this] {
        QByteArray text;
        for (int c = m_in.get(); c > 0; c = m_in.get())
            text += char(c);
        return text;
    };
    if (flags & 4) { // extra field
        const QByteArray length = m_in.read(2);
        m_in.read(qint64(le(length, 0, 2)));
    }
    const bool first = !m_inflate;
    if (flags & 8) {
        const QByteArray name = zeroTerminated();
        if (first)
            m_name = QString::fromLatin1(name); // RFC 1952: ISO 8859-1
    }
    if (flags & 16)
        zeroTerminated(); // comment
    if (flags & 2)
        m_in.read(2); // header CRC
    if (first)
        m_modified = quint32(le(fixed, 4, 4));
    m_inflate = std::make_unique<Inflate>(m_in);
    m_crc = Crc32();
    m_memberSize = 0;
    return true;
}

bool GzipStream::trailer()
{
    m_in.seek(m_inflate->inputPosition());
    const QByteArray end = m_in.read(8);
    if (end.size() < 8 || quint32(le(end, 0, 4)) != m_crc.value() || quint32(le(end, 4, 4)) != m_memberSize) {
        m_error = QCoreApplication::translate("wplus::archives",
                                              "The checksum of the compressed data does not match: the file is damaged.");
        return false;
    }
    return true;
}

qint64 GzipStream::read(char *out, qint64 max)
{
    while (!m_done) {
        if (!m_inflate && !header())
            return -1;
        const qint64 got = m_inflate->read(out, max);
        if (got < 0) {
            m_error = m_inflate->error();
            return -1;
        }
        if (got > 0) {
            m_crc.add(out, got);
            m_memberSize += quint32(got);
            return got;
        }
        if (!trailer())
            return -1;
        // Another member? Anything else after it (zeros some tools add) is ignored.
        const qint64 next = m_in.position();
        if (m_in.get() == 0x1F && m_in.get() == 0x8B) {
            m_in.seek(next);
            if (!header())
                return -1;
        } else {
            m_done = true;
        }
    }
    return 0;
}

} // namespace wplus::archives
