#include "Lzma.h"

#include <QCoreApplication>

#include <algorithm>

namespace wplus::archives {

namespace {

QString damaged()
{
    return QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
}

// Where each group of probabilities starts (LZMA's model, as in its specification).
constexpr int kIsMatch = 0;                  // 12 states x 16 positions
constexpr int kIsRep = kIsMatch + 192;       // 12
constexpr int kIsRepG0 = kIsRep + 12;        // 12
constexpr int kIsRepG1 = kIsRepG0 + 12;      // 12
constexpr int kIsRepG2 = kIsRepG1 + 12;      // 12
constexpr int kIsRep0Long = kIsRepG2 + 12;   // 192
constexpr int kPosSlot = kIsRep0Long + 192;  // 4 x 64
constexpr int kSpecPos = kPosSlot + 256;     // 115
constexpr int kAlign = kSpecPos + 115;       // 16
constexpr int kLength = kAlign + 16;         // 514 each: choice, choice 2, low 16 x 8, mid 16 x 8, high 256
constexpr int kRepLength = kLength + 514;
constexpr int kLiteral = kRepLength + 514;   // 0x300 per literal state

// The x86 branch converter of the LZMA SDK (decoding): `ip` is the position of data[0] in the
// stream, `state` carries over between calls. Returns how many bytes are done.
size_t x86Convert(quint8 *data, size_t size, quint32 ip, quint32 &state)
{
    static constexpr bool kAllowed[8] = {true, true, true, false, true, false, false, false};
    static constexpr int kBitNumber[8] = {0, 1, 2, 2, 3, 3, 3, 3};
    const auto msByte = [](quint8 b) { return b == 0 || b == 0xFF; };
    if (size < 5)
        return 0;
    ip += 5;
    size_t position = 0;
    size_t previous = size_t(0) - 1;
    quint32 mask = state & 7;
    for (;;) {
        quint8 *p = data + position;
        quint8 *const limit = data + size - 4;
        for (; p < limit; ++p)
            if ((*p & 0xFE) == 0xE8)
                break;
        position = size_t(p - data);
        if (p >= limit)
            break;
        previous = position - previous;
        if (previous > 3) {
            mask = 0;
        } else {
            mask = (mask << (int(previous) - 1)) & 7;
            if (mask != 0) {
                const quint8 b = p[4 - kBitNumber[mask]];
                if (!kAllowed[mask] || msByte(b)) {
                    previous = position;
                    mask = ((mask << 1) & 7) | 1;
                    ++position;
                    continue;
                }
            }
        }
        previous = position;
        if (msByte(p[4])) {
            quint32 source = (quint32(p[4]) << 24) | (quint32(p[3]) << 16) | (quint32(p[2]) << 8) | quint32(p[1]);
            quint32 target = 0;
            for (;;) {
                target = source - (ip + quint32(position));
                if (mask == 0)
                    break;
                const int index = kBitNumber[mask] * 8;
                if (!msByte(quint8(target >> (24 - index))))
                    break;
                source = target ^ ((quint32(1) << (32 - index)) - 1);
            }
            p[4] = quint8(~(((target >> 24) & 1) - 1));
            p[3] = quint8(target >> 16);
            p[2] = quint8(target >> 8);
            p[1] = quint8(target);
            position += 5;
        } else {
            mask = ((mask << 1) & 7) | 1;
            ++position;
        }
    }
    previous = position - previous;
    state = previous > 3 ? 0 : (mask << (int(previous) - 1)) & 7;
    return position;
}

// CRC-64 (ECMA-182, as in XZ).
class Crc64
{
public:
    static quint64 add(quint64 crc, const char *data, qint64 size)
    {
        static const std::array<quint64, 256> table = [] {
            std::array<quint64, 256> t{};
            for (quint64 i = 0; i < 256; ++i) {
                quint64 c = i;
                for (int k = 0; k < 8; ++k)
                    c = c & 1 ? 0xC96C5795D7870F42ull ^ (c >> 1) : c >> 1;
                t[size_t(i)] = c;
            }
            return t;
        }();
        crc = ~crc;
        for (qint64 i = 0; i < size; ++i)
            crc = table[size_t((crc ^ uchar(data[i])) & 0xFF)] ^ (crc >> 8);
        return ~crc;
    }
};

} // namespace

// ---------------------------------------------------------------- LZMA

LzmaDecoder::LzmaDecoder(ByteInput &input, int properties, quint32 dictionary, qint64 size)
    : m_in(input)
    , m_dictionary(std::max<quint32>(dictionary, 4096))
    , m_left(size)
{
    if (!setProperties(properties)) {
        fail();
        return;
    }
    resetState();
    if (!startRange())
        fail();
}

LzmaDecoder::LzmaDecoder(ByteInput &input, int dictionaryProperty)
    : m_in(input)
    , m_lzma2(true)
    , m_state(State::Lzma2Chunk)
{
    if (dictionaryProperty > 40) {
        fail();
        return;
    }
    m_dictionary = dictionaryProperty == 40 ? 0xFFFFFFFFu
                                            : size_t(2 | (dictionaryProperty & 1)) << (dictionaryProperty / 2 + 11);
}

std::unique_ptr<LzmaDecoder> LzmaDecoder::withProperties(ByteInput &input, qint64 size)
{
    const QByteArray properties = input.read(5);
    if (properties.size() < 5 || uchar(properties[0]) >= 9 * 5 * 5)
        return nullptr;
    return std::make_unique<LzmaDecoder>(input, uchar(properties[0]), quint32(le(properties, 1, 4)), size);
}

bool LzmaDecoder::setProperties(int properties)
{
    if (properties < 0 || properties >= 9 * 5 * 5)
        return false;
    m_lc = properties % 9;
    m_lp = properties / 9 % 5;
    m_pb = properties / 45;
    if (m_lzma2 && m_lc + m_lp > 4)
        return false;
    m_needProperties = false;
    return true;
}

void LzmaDecoder::resetState()
{
    m_probabilities.assign(size_t(kLiteral + (0x300 << (m_lc + m_lp))), quint16(1024));
    m_stateIndex = 0;
    std::fill(std::begin(m_reps), std::end(m_reps), 0u);
}

bool LzmaDecoder::startRange()
{
    m_range = 0xFFFFFFFFu;
    m_code = 0;
    if (m_in.get() < 0)
        return false;
    for (int i = 0; i < 4; ++i) {
        const int c = m_in.get();
        if (c < 0)
            return false;
        m_code = (m_code << 8) | quint32(c);
    }
    return m_code != m_range;
}

int LzmaDecoder::bit(quint16 &probability)
{
    const quint32 bound = (m_range >> 11) * probability;
    int value;
    if (m_code < bound) {
        m_range = bound;
        probability = quint16(probability + ((2048 - probability) >> 5));
        value = 0;
    } else {
        m_range -= bound;
        m_code -= bound;
        probability = quint16(probability - (probability >> 5));
        value = 1;
    }
    if (m_range < (1u << 24)) {
        const int c = m_in.get();
        m_inputEnded = m_inputEnded || c < 0;
        m_range <<= 8;
        m_code = (m_code << 8) | quint32(c < 0 ? 0 : c);
    }
    return value;
}

quint32 LzmaDecoder::directBits(int count)
{
    quint32 result = 0;
    while (count-- > 0) {
        m_range >>= 1;
        m_code -= m_range;
        const quint32 t = 0 - (m_code >> 31);
        m_code += m_range & t;
        if (m_range < (1u << 24)) {
            const int c = m_in.get();
            m_inputEnded = m_inputEnded || c < 0;
            m_range <<= 8;
            m_code = (m_code << 8) | quint32(c < 0 ? 0 : c);
        }
        result = (result << 1) + (t + 1);
    }
    return result;
}

quint32 LzmaDecoder::tree(quint16 *probabilities, int bits)
{
    quint32 m = 1;
    for (int i = 0; i < bits; ++i)
        m = (m << 1) + quint32(bit(probabilities[m]));
    return m - (quint32(1) << bits);
}

quint32 LzmaDecoder::reverseTree(quint16 *probabilities, int bits)
{
    quint32 m = 1, symbol = 0;
    for (int i = 0; i < bits; ++i) {
        const quint32 b = quint32(bit(probabilities[m]));
        m = (m << 1) + b;
        symbol |= b << i;
    }
    return symbol;
}

quint32 LzmaDecoder::length(quint16 *decoder, int posState)
{
    if (bit(decoder[0]) == 0)
        return tree(decoder + 2 + posState * 8, 3);
    if (bit(decoder[1]) == 0)
        return 8 + tree(decoder + 2 + 128 + posState * 8, 3);
    return 16 + tree(decoder + 2 + 256, 8);
}

bool LzmaDecoder::symbol()
{
    quint16 *const p = m_probabilities.data();
    const int posState = int(m_total & ((1 << m_pb) - 1));
    const int state = m_stateIndex;
    const bool empty = !m_full && m_pos == 0;
    if (bit(p[kIsMatch + (state << 4) + posState]) == 0) {
        const unsigned previous = empty ? 0 : uchar(back(1));
        const int literalState = int(((m_total & ((1 << m_lp) - 1)) << m_lc) + (previous >> (8 - m_lc)));
        quint16 *const probabilities = p + kLiteral + 0x300 * literalState;
        unsigned s = 1;
        if (state >= 7) {
            if (empty)
                return false;
            unsigned match = uchar(back(m_reps[0] + 1));
            do {
                const unsigned matchBit = (match >> 7) & 1;
                match <<= 1;
                const unsigned b = unsigned(bit(probabilities[((1 + matchBit) << 8) + s]));
                s = (s << 1) | b;
                if (matchBit != b)
                    break;
            } while (s < 0x100);
        }
        while (s < 0x100)
            s = (s << 1) | unsigned(bit(probabilities[s]));
        put(char(s - 0x100));
        m_stateIndex = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
        m_copyLength = 0;
        if (m_left > 0)
            --m_left;
        return true;
    }
    quint32 len = 0;
    if (bit(p[kIsRep + state])) {
        if (empty)
            return false;
        if (bit(p[kIsRepG0 + state]) == 0) {
            if (bit(p[kIsRep0Long + (state << 4) + posState]) == 0) { // one byte at the last distance
                m_stateIndex = state < 7 ? 9 : 11;
                put(back(m_reps[0] + 1));
                m_copyLength = 0;
                if (m_left > 0)
                    --m_left;
                return true;
            }
        } else {
            quint32 distance;
            if (bit(p[kIsRepG1 + state]) == 0) {
                distance = m_reps[1];
            } else {
                if (bit(p[kIsRepG2 + state]) == 0) {
                    distance = m_reps[2];
                } else {
                    distance = m_reps[3];
                    m_reps[3] = m_reps[2];
                }
                m_reps[2] = m_reps[1];
            }
            m_reps[1] = m_reps[0];
            m_reps[0] = distance;
        }
        len = length(p + kRepLength, posState);
        m_stateIndex = state < 7 ? 8 : 11;
    } else {
        m_reps[3] = m_reps[2];
        m_reps[2] = m_reps[1];
        m_reps[1] = m_reps[0];
        len = length(p + kLength, posState);
        m_stateIndex = state < 7 ? 7 : 10;
        // The distance.
        const quint32 lengthState = std::min<quint32>(len, 3);
        const quint32 slot = tree(p + kPosSlot + (lengthState << 6), 6);
        quint32 distance = slot;
        if (slot >= 4) {
            const int direct = int(slot >> 1) - 1;
            distance = (2 | (slot & 1)) << direct;
            if (slot < 14) {
                distance += reverseTree(p + kSpecPos + distance - slot, direct);
            } else {
                distance += directBits(direct - 4) << 4;
                distance += reverseTree(p + kAlign, 4);
            }
        }
        if (distance == 0xFFFFFFFFu) { // the end marker
            if (m_lzma2 || m_left > 0)
                return false;
            m_state = State::Done;
            m_copyLength = 0;
            return true;
        }
        m_reps[0] = distance;
        const size_t available = m_full ? m_window.size() : m_pos;
        if (distance >= available || distance >= m_dictionary)
            return false;
    }
    m_copyLength = len + 2;
    return true;
}

qint64 LzmaDecoder::fail()
{
    m_state = State::Failed;
    if (m_error.isEmpty())
        m_error = damaged();
    return -1;
}

bool LzmaDecoder::lzma2Chunk()
{
    const int control = m_in.get();
    if (control < 0)
        return false;
    if (control == 0) {
        m_state = State::Done;
        return true;
    }
    const auto size16 = [this]() -> qint64 {
        const int high = m_in.get(), low = m_in.get();
        return high < 0 || low < 0 ? -1 : ((high << 8) | low) + 1;
    };
    if (control == 1 || control == 2) { // stored, 1: after a dictionary reset
        if (control == 1) {
            m_pos = 0;
            m_full = false;
            m_total = 0;
        }
        m_left = size16();
        if (m_left < 0)
            return false;
        m_state = State::Stored;
        return true;
    }
    if (control < 0x80)
        return false;
    const qint64 low = size16();
    const qint64 packed = size16();
    if (low < 0 || packed < 0)
        return false;
    m_left = (qint64(control & 0x1F) << 16) + low;
    const int reset = (control >> 5) & 3;
    if (reset == 3) {
        m_pos = 0;
        m_full = false;
        m_total = 0;
    }
    if (reset >= 2) {
        if (!setProperties(m_in.get()))
            return false;
    } else if (m_needProperties) {
        return false;
    }
    if (reset >= 1)
        resetState();
    if (!startRange())
        return false;
    m_state = State::Symbols;
    return true;
}

qint64 LzmaDecoder::read(char *out, qint64 max)
{
    qint64 done = 0;
    while (done < max) {
        if (m_copyLength > 0) {
            qint64 run = std::min(m_copyLength, max - done);
            if (m_left >= 0)
                run = std::min(run, m_left);
            const quint32 distance = m_reps[0] + 1;
            for (qint64 i = 0; i < run; ++i) {
                const char byte = back(distance);
                out[done++] = byte;
                put(byte);
            }
            m_copyLength -= run;
            if (m_left >= 0) {
                m_left -= run;
                if (m_left == 0)
                    m_copyLength = 0; // longer than the data: ends here
            }
            continue;
        }
        switch (m_state) {
        case State::Lzma2Chunk:
            if (!lzma2Chunk())
                return fail();
            break;
        case State::Stored: {
            if (m_left == 0) {
                m_state = State::Lzma2Chunk;
                break;
            }
            const qint64 run = std::min(m_left, max - done);
            const qint64 got = m_in.read(out + done, run);
            if (got < run)
                return fail();
            for (qint64 i = 0; i < got; ++i)
                put(out[done + i]);
            done += got;
            m_left -= got;
            break;
        }
        case State::Symbols:
            if (m_left == 0) {
                m_state = m_lzma2 ? State::Lzma2Chunk : State::Done;
                break;
            }
            if (!symbol() || m_inputEnded)
                return fail();
            if (m_state == State::Done)
                return done;
            if (m_copyLength == 0)
                out[done++] = back(1);
            break;
        case State::Done:
            return done;
        case State::Failed:
            return -1;
        }
    }
    return done;
}

// ---------------------------------------------------------------- x86 filter

X86Filter::X86Filter(std::unique_ptr<Decoder> inner)
    : m_inner(std::move(inner))
    , m_buffer(1 << 16)
{
}

qint64 X86Filter::read(char *out, qint64 max)
{
    while (m_done == m_ready) {
        if (m_end)
            return 0;
        std::memmove(m_buffer.data(), m_buffer.data() + m_done, m_filled - m_done);
        m_ready -= m_done;
        m_filled -= m_done;
        m_done = 0;
        const qint64 got = m_inner->read(m_buffer.data() + m_filled, qint64(m_buffer.size() - m_filled));
        if (got < 0)
            return -1;
        if (got == 0) { // the last bytes stay as they are
            m_end = true;
            m_ready = m_filled;
            continue;
        }
        m_filled += size_t(got);
        const size_t converted = x86Convert(reinterpret_cast<quint8 *>(m_buffer.data()) + m_ready, m_filled - m_ready, m_ip, m_state);
        m_ip += quint32(converted);
        m_ready += converted;
    }
    const size_t take = std::min<size_t>(size_t(max), m_ready - m_done);
    std::memcpy(out, m_buffer.data() + m_done, take);
    m_done += take;
    return qint64(take);
}

// ---------------------------------------------------------------- XZ

XzStream::XzStream(Reader read, qint64 size)
    : m_in(std::move(read), 0, size)
{
}

qint64 XzStream::fail(const QString &error)
{
    m_error = error;
    m_block.reset();
    return -1;
}

bool XzStream::streamHeader()
{
    const QByteArray header = m_in.read(12);
    Crc32 crc;
    crc.add(header.constData() + 6, 2);
    if (header.size() < 12 || !header.startsWith(QByteArray("\xFD" "7zXZ\0", 6)) || header[6] != 0
        || crc.value() != quint32(le(header, 8, 4))) {
        m_error = damaged();
        return false;
    }
    m_check = header[7] & 0x0F;
    m_inStream = true;
    return true;
}

namespace {

bool xzNumber(const QByteArray &bytes, qsizetype &at, quint64 &value)
{
    value = 0;
    for (int shift = 0; shift < 63 && at < bytes.size(); shift += 7) {
        const uchar b = uchar(bytes[at++]);
        value |= quint64(b & 0x7F) << shift;
        if (!(b & 0x80))
            return true;
    }
    return false;
}

int checkSize(int check)
{
    return check == 0 ? 0 : 4 << ((check - 1) / 3);
}

} // namespace

bool XzStream::blockHeader()
{
    m_blockStart = m_in.position();
    const int first = m_in.get();
    if (first < 0) {
        m_error = damaged();
        return false;
    }
    if (first == 0)
        return index();
    QByteArray header = QByteArray(1, char(first)) + m_in.read(first * 4 + 3);
    Crc32 crc;
    crc.add(header.constData(), header.size() - 4);
    if (header.size() != (first + 1) * 4 || crc.value() != quint32(le(header, header.size() - 4, 4))) {
        m_error = damaged();
        return false;
    }
    const int flags = uchar(header[1]);
    const int filters = (flags & 3) + 1;
    qsizetype at = 2;
    quint64 ignored = 0;
    if ((flags & 0x3C) || ((flags & 0x40) && !xzNumber(header, at, ignored)) || ((flags & 0x80) && !xzNumber(header, at, ignored))) {
        m_error = damaged();
        return false;
    }
    bool x86 = false;
    int dictionary = -1;
    for (int i = 0; i < filters; ++i) {
        quint64 id = 0, size = 0;
        if (!xzNumber(header, at, id) || !xzNumber(header, at, size) || at + qsizetype(size) > header.size() - 4) {
            m_error = damaged();
            return false;
        }
        if (id == 0x21 && i == filters - 1 && size == 1) {
            dictionary = uchar(header[at]);
        } else if (id == 0x04 && i < filters - 1 && !x86 && (size == 0 || le(header, at, 4) == 0)) {
            x86 = true;
        } else {
            m_error = QCoreApplication::translate("wplus::archives", "The data uses the filter 0x%1, which is not supported.")
                          .arg(QString::number(id, 16).toUpper());
            return false;
        }
        at += qsizetype(size);
    }
    std::unique_ptr<Decoder> decoder = std::make_unique<LzmaDecoder>(m_in, dictionary);
    if (x86)
        decoder = std::make_unique<X86Filter>(std::move(decoder));
    m_block = std::move(decoder);
    m_crc32 = Crc32();
    m_crc64 = 0;
    return true;
}

bool XzStream::blockEnd()
{
    while ((m_in.position() - m_blockStart) % 4 != 0)
        if (m_in.get() != 0) {
            m_error = damaged();
            return false;
        }
    const QByteArray check = m_in.read(checkSize(m_check));
    if (check.size() != checkSize(m_check) || (m_check == 1 && quint32(le(check, 0, 4)) != m_crc32.value())
        || (m_check == 4 && le(check, 0, 8) != m_crc64)) {
        m_error = QCoreApplication::translate("wplus::archives",
                                              "The checksum of the compressed data does not match: the file is damaged.");
        return false;
    }
    m_block.reset();
    return true;
}

bool XzStream::index()
{
    // The records (their sizes are not needed here), padding, CRC-32, then the stream footer.
    const auto number = [this](quint64 &value) {
        value = 0;
        for (int shift = 0; shift < 63; shift += 7) {
            const int b = m_in.get();
            if (b < 0)
                return false;
            value |= quint64(b & 0x7F) << shift;
            if (!(b & 0x80))
                return true;
        }
        return false;
    };
    quint64 records = 0, ignored = 0;
    if (!number(records)) {
        m_error = damaged();
        return false;
    }
    for (quint64 i = 0; i < records * 2; ++i)
        if (!number(ignored)) {
            m_error = damaged();
            return false;
        }
    while ((m_in.position() - m_blockStart) % 4 != 0)
        m_in.get();
    const QByteArray rest = m_in.read(4 + 12);
    if (rest.size() < 16 || rest.mid(14, 2) != "YZ") {
        m_error = damaged();
        return false;
    }
    m_inStream = false;
    // Stream padding (zeros, in fours), then maybe another stream.
    while (true) {
        const qint64 at = m_in.position();
        const QByteArray four = m_in.read(4);
        if (four.isEmpty()) {
            m_done = true;
            return true;
        }
        if (four != QByteArray(4, '\0')) {
            m_in.seek(at);
            return true;
        }
    }
}

qint64 XzStream::read(char *out, qint64 max)
{
    while (!m_done) {
        if (!m_inStream) {
            if (!streamHeader())
                return -1;
            continue;
        }
        if (!m_block) {
            if (!blockHeader())
                return -1;
            continue;
        }
        const qint64 got = m_block->read(out, max);
        if (got < 0)
            return fail(m_block->error());
        if (got > 0) {
            if (m_check == 1)
                m_crc32.add(out, got);
            else if (m_check == 4)
                m_crc64 = Crc64::add(m_crc64, out, got);
            return got;
        }
        if (!blockEnd())
            return -1;
    }
    return 0;
}

} // namespace wplus::archives
