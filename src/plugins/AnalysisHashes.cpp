#include "AnalysisHashes.h"

#include "PeOrdinals.h"

#include <QCryptographicHash>
#include <QStringList>
#include <QtEndian>

#include <algorithm>

namespace wplus {

namespace {

constexpr qint64 kChunk = 4 * 1024 * 1024;

// ---------------------------------------------------------------- TLSH

// The Pearson table of the reference implementation (trendmicro/tlsh, Apache-2.0 or BSD).
constexpr quint8 kPearson[256] = {
    1, 87, 49, 12, 176, 178, 102, 166, 121, 193, 6, 84, 249, 230, 44, 163,
    14, 197, 213, 181, 161, 85, 218, 80, 64, 239, 24, 226, 236, 142, 38, 200,
    110, 177, 104, 103, 141, 253, 255, 50, 77, 101, 81, 18, 45, 96, 31, 222,
    25, 107, 190, 70, 86, 237, 240, 34, 72, 242, 20, 214, 244, 227, 149, 235,
    97, 234, 57, 22, 60, 250, 82, 175, 208, 5, 127, 199, 111, 62, 135, 248,
    174, 169, 211, 58, 66, 154, 106, 195, 245, 171, 17, 187, 182, 179, 0, 243,
    132, 56, 148, 75, 128, 133, 158, 100, 130, 126, 91, 13, 153, 246, 216, 219,
    119, 68, 223, 78, 83, 88, 201, 99, 122, 11, 92, 32, 136, 114, 52, 10,
    138, 30, 48, 183, 156, 35, 61, 26, 143, 74, 251, 94, 129, 162, 63, 152,
    170, 7, 115, 167, 241, 206, 3, 150, 55, 59, 151, 220, 90, 53, 23, 131,
    125, 173, 15, 238, 79, 95, 89, 16, 105, 137, 225, 224, 217, 160, 37, 123,
    118, 73, 2, 157, 46, 116, 9, 145, 134, 228, 207, 212, 202, 215, 69, 229,
    27, 188, 67, 124, 168, 252, 42, 4, 29, 108, 21, 247, 19, 205, 39, 203,
    233, 40, 186, 147, 198, 192, 155, 33, 164, 191, 98, 204, 165, 180, 117, 76,
    140, 36, 210, 172, 41, 54, 159, 8, 185, 232, 113, 196, 231, 47, 146, 120,
    51, 65, 28, 144, 254, 221, 93, 189, 194, 139, 112, 43, 71, 109, 184, 209};

// The upper bounds of the length classes (the "L value").
constexpr quint32 kLengthClasses[170] = {
    1, 2, 3, 5, 7, 11, 17, 25, 38, 57, 86, 129, 194, 291, 437, 656, 854, 1110, 1443, 1876, 2439, 3171, 3475, 3823,
    4205, 4626, 5088, 5597, 6157, 6772, 7450, 8195, 9014, 9916, 10907, 11998, 13198, 14518, 15970, 17567, 19323,
    21256, 23382, 25720, 28292, 31121, 34233, 37656, 41422, 45564, 50121, 55133, 60646, 66711, 73382, 80721, 88793,
    97672, 107439, 118183, 130002, 143002, 157302, 173032, 190335, 209369, 230306, 253337, 278670, 306538, 337191,
    370911, 408002, 448802, 493682, 543050, 597356, 657091, 722800, 795081, 874589, 962048, 1058252, 1164078,
    1280486, 1408534, 1549388, 1704327, 1874759, 2062236, 2268459, 2495305, 2744836, 3019320, 3321252, 3653374,
    4018711, 4420582, 4862641, 5348905, 5883796, 6472176, 7119394, 7831333, 8614467, 9475909, 10423501, 11465851,
    12612437, 13873681, 15261050, 16787154, 18465870, 20312458, 22343706, 24578077, 27035886, 29739474, 32713425,
    35984770, 39583245, 43541573, 47895730, 52685306, 57953837, 63749221, 70124148, 77136564, 84850228, 93335252,
    102668779, 112935659, 124229227, 136652151, 150317384, 165349128, 181884040, 200072456, 220079703, 242087671,
    266296456, 292926096, 322218735, 354440623, 389884688, 428873168, 471760495, 518936559, 570830240, 627913311,
    690704607, 759775136, 835752671, 919327967, 1011260767, 1112386880, 1223623232, 1345985727, 1480584256,
    1628642751, 1791507135, 1970657856, 2167723648u, 2384496256u, 2622945920u, 2885240448u, 3173764736u,
    3491141248u, 3840255616u, 4224281216u};

inline quint8 mapping(quint8 salt, quint8 i, quint8 j, quint8 k)
{
    return kPearson[kPearson[kPearson[salt ^ i] ^ j] ^ k];
}

// The reference's binary search, kept as it is so lengths on a class border agree.
quint8 lengthClass(quint32 length)
{
    int bottom = 0;
    int top = 170;
    int index = 85;
    for (;;) {
        if (index == 0)
            return 0;
        if (index >= 170)
            return 169;
        if (length <= kLengthClasses[index] && length > kLengthClasses[index - 1])
            return quint8(index);
        if (length < kLengthClasses[index])
            top = index - 1;
        else
            bottom = index + 1;
        index = (bottom + top) / 2;
    }
}

quint8 swapNibbles(quint8 value)
{
    return quint8((value >> 4) | (value << 4));
}

// ---------------------------------------------------------------- PE files

struct PeFile
{
    const ByteReader &read;
    qint64 size = 0;
    qint64 header = 0;   // "PE\0\0"
    qint64 optional = 0; // the optional header
    bool pe64 = false;
    quint32 fileAlignment = 0;
    struct Section
    {
        quint32 address, virtualSize, rawSize, rawOffset;
    };
    std::vector<Section> sections;

    quint32 u32(const QByteArray &bytes, qsizetype at) const
    {
        return at >= 0 && at + 4 <= bytes.size() ? qFromLittleEndian<quint32>(bytes.constData() + at) : 0;
    }
    quint16 u16(const QByteArray &bytes, qsizetype at) const
    {
        return at >= 0 && at + 2 <= bytes.size() ? qFromLittleEndian<quint16>(bytes.constData() + at) : 0;
    }

    bool open()
    {
        const QByteArray dos = read(0, 64);
        if (dos.size() < 64 || !dos.startsWith("MZ"))
            return false;
        header = u32(dos, 0x3C);
        const QByteArray head = read(header, 24 + 240);
        if (!head.startsWith(QByteArray("PE\0\0", 4)))
            return false;
        const int count = u16(head, 6);
        const int optionalSize = u16(head, 20);
        const quint16 magic = u16(head, 24);
        if (magic != 0x10B && magic != 0x20B)
            return false;
        pe64 = magic == 0x20B;
        optional = header + 24;
        fileAlignment = u32(head, 24 + 36);
        const QByteArray table = read(optional + optionalSize, qint64(count) * 40);
        for (int i = 0; i < count && (i + 1) * 40 <= table.size(); ++i)
            sections.push_back({u32(table, i * 40 + 12), u32(table, i * 40 + 8), u32(table, i * 40 + 16), u32(table, i * 40 + 20)});
        return true;
    }
    // Data directory `index`: its RVA (0 when missing).
    quint32 directory(int index) const
    {
        const QByteArray head = read(optional, 240);
        const int countAt = pe64 ? 108 : 92;
        if (quint32(index) >= u32(head, countAt))
            return 0;
        return u32(head, countAt + 4 + index * 8);
    }
    // The file offset of an RVA, as pefile maps it (raw pointers rounded down to 512 bytes
    // when the file alignment is at least that); -1 outside the file.
    qint64 offsetOf(quint32 rva) const
    {
        for (const Section &s : sections) {
            const quint32 extent = std::max(s.virtualSize, s.rawSize);
            if (rva >= s.address && rva - s.address < extent) {
                const quint32 raw = fileAlignment >= 0x200 ? s.rawOffset & ~0x1FFu : s.rawOffset;
                return qint64(raw) + (rva - s.address);
            }
        }
        const quint32 first = sections.empty() ? quint32(size) : sections.front().rawOffset;
        return rva < first ? qint64(rva) : -1;
    }
    QByteArray string(quint32 rva, qint64 max = 512) const
    {
        const qint64 at = offsetOf(rva);
        if (at < 0 || at >= size)
            return {};
        QByteArray bytes = read(at, max);
        const qsizetype end = bytes.indexOf('\0');
        return end < 0 ? bytes : bytes.first(end);
    }
};

QString ordinalName(const QByteArray &dll, quint32 ordinal)
{
    const auto lookUp = [ordinal](const auto &table) -> QString {
        for (const auto &entry : table)
            if (entry.ordinal == ordinal)
                return QString::fromLatin1(entry.name);
        return {};
    };
    QString name;
    if (dll == "oleaut32.dll")
        name = lookUp(peordinals::oleaut32);
    else if (dll == "ws2_32.dll")
        name = lookUp(peordinals::ws2_32);
    else if (dll == "wsock32.dll")
        name = lookUp(peordinals::wsock32);
    return name.isEmpty() ? QStringLiteral("ord%1").arg(ordinal) : name;
}

} // namespace

void Tlsh::add(QByteArrayView bytes)
{
    for (const char byte : bytes) {
        // m_window[0] is the newest byte.
        m_window[4] = m_window[3];
        m_window[3] = m_window[2];
        m_window[2] = m_window[1];
        m_window[1] = m_window[0];
        m_window[0] = quint8(byte);
        if (++m_length < 5)
            continue;
        const quint8 c0 = m_window[0], c1 = m_window[1], c2 = m_window[2], c3 = m_window[3], c4 = m_window[4];
        m_checksum = mapping(1, c0, c1, m_checksum);
        ++m_buckets[mapping(49, c0, c1, c2)];
        ++m_buckets[mapping(12, c0, c1, c3)];
        ++m_buckets[mapping(178, c0, c2, c3)];
        ++m_buckets[mapping(166, c0, c2, c4)];
        ++m_buckets[mapping(84, c0, c1, c4)];
        ++m_buckets[mapping(230, c0, c3, c4)];
    }
}

QString Tlsh::digest() const
{
    if (m_length < 50)
        return {};
    std::array<quint32, 128> sorted;
    std::copy_n(m_buckets.begin(), 128, sorted.begin());
    std::sort(sorted.begin(), sorted.end());
    const quint32 q1 = sorted[31], q2 = sorted[63], q3 = sorted[95];
    if (q3 == 0)
        return {};
    const auto nonzero = std::count_if(m_buckets.begin(), m_buckets.begin() + 128, [](quint32 b) { return b > 0; });
    if (nonzero <= 64)
        return {};
    std::array<quint8, 32> code{};
    for (int i = 0; i < 32; ++i) {
        quint8 h = 0;
        for (int j = 0; j < 4; ++j) {
            const quint32 k = m_buckets[size_t(4 * i + j)];
            if (q3 < k)
                h += quint8(3 << (j * 2));
            else if (q2 < k)
                h += quint8(2 << (j * 2));
            else if (q1 < k)
                h += quint8(1 << (j * 2));
        }
        code[size_t(i)] = h;
    }
    const quint8 q1Ratio = quint8((quint64(q1) * 100 / q3) % 16);
    const quint8 q2Ratio = quint8((quint64(q2) * 100 / q3) % 16);
    QByteArray bytes;
    bytes += char(swapNibbles(m_checksum));
    bytes += char(swapNibbles(lengthClass(m_length)));
    bytes += char(swapNibbles(quint8(q1Ratio | (q2Ratio << 4))));
    for (int i = 31; i >= 0; --i)
        bytes += char(code[size_t(i)]);
    return QStringLiteral("T1") + QString::fromLatin1(bytes.toHex().toUpper());
}

// Follows ppdeep (Marcin Ulikowski, Apache-2.0), a port of ssdeep's fuzzy.c; the tables are
// ssdeep's (see THIRD-PARTY-NOTICES.md).
QString ssdeepHash(const ByteReader &read, qint64 size, const std::atomic_bool &cancelled)
{
    static constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static constexpr quint8 kFnv[64] = {
        0x00, 0x13, 0x26, 0x39, 0x0c, 0x1f, 0x32, 0x05, 0x18, 0x2b, 0x3e, 0x11, 0x24, 0x37, 0x0a, 0x1d,
        0x30, 0x03, 0x16, 0x29, 0x3c, 0x0f, 0x22, 0x35, 0x08, 0x1b, 0x2e, 0x01, 0x14, 0x27, 0x3a, 0x0d,
        0x20, 0x33, 0x06, 0x19, 0x2c, 0x3f, 0x12, 0x25, 0x38, 0x0b, 0x1e, 0x31, 0x04, 0x17, 0x2a, 0x3d,
        0x10, 0x23, 0x36, 0x09, 0x1c, 0x2f, 0x02, 0x15, 0x28, 0x3b, 0x0e, 0x21, 0x34, 0x07, 0x1a, 0x2d};
    constexpr int kLength = 64;
    constexpr quint8 kInit = 0x27;
    quint32 blockSize = 3;
    while (qint64(blockSize) * kLength < size)
        blockSize *= 2;
    quint32 rolling = 0;
    for (;;) {
        quint32 window[7] = {};
        quint32 h1 = 0, h2 = 0, h3 = 0;
        int n = 0;
        quint8 block1 = kInit, block2 = kInit;
        QByteArray hash1, hash2;
        char last1 = 0, last2 = 0;
        for (qint64 position = 0; position < size; position += kChunk) {
            if (cancelled)
                return {};
            const QByteArray chunk = read(position, std::min(kChunk, size - position));
            if (chunk.isEmpty())
                break;
            for (const char c : chunk) {
                const quint8 b = quint8(c);
                block1 = kFnv[block1] ^ (b & 0x3F);
                block2 = kFnv[block2] ^ (b & 0x3F);
                h2 = h2 - h1 + 7 * b;
                h1 = h1 + b - window[n];
                window[n] = b;
                n = (n + 1) % 7;
                h3 = (h3 << 5) ^ b;
                rolling = h1 + h2 + h3;
                if (rolling % blockSize == blockSize - 1) {
                    last1 = kBase64[block1];
                    if (hash1.size() < kLength - 1) {
                        hash1 += kBase64[block1];
                        block1 = kInit;
                        last1 = 0;
                    }
                    if (rolling % (blockSize * 2) == blockSize * 2 - 1) {
                        last2 = kBase64[block2];
                        if (hash2.size() < kLength / 2 - 1) {
                            hash2 += kBase64[block2];
                            block2 = kInit;
                            last2 = 0;
                        }
                    }
                }
            }
        }
        if (blockSize > 3 && hash1.size() < kLength / 2) {
            blockSize /= 2;
            continue;
        }
        if (rolling != 0) {
            hash1 += kBase64[block1];
            hash2 += kBase64[block2];
        } else {
            if (last1)
                hash1 += last1;
            if (last2)
                hash2 += last2;
        }
        return QStringLiteral("%1:%2:%3").arg(blockSize).arg(QString::fromLatin1(hash1), QString::fromLatin1(hash2));
    }
}

QString imphash(const ByteReader &read, qint64 size)
{
    PeFile pe{read, size};
    if (!pe.open())
        return {};
    const quint32 importRva = pe.directory(1);
    if (!importRva)
        return {};
    QStringList parts;
    const int thunkSize = pe.pe64 ? 8 : 4;
    for (int index = 0; index < 4096; ++index) {
        const qint64 at = pe.offsetOf(importRva + quint32(index * 20));
        if (at < 0)
            break;
        const QByteArray descriptor = read(at, 20);
        if (descriptor.size() < 20 || descriptor.count('\0') == 20)
            break;
        const quint32 lookup = pe.u32(descriptor, 0);
        const quint32 nameRva = pe.u32(descriptor, 12);
        const quint32 firstThunk = pe.u32(descriptor, 16);
        const QByteArray dll = pe.string(nameRva).toLower();
        if (dll.isEmpty())
            continue;
        QString library = QString::fromLatin1(dll);
        if (const qsizetype dot = library.lastIndexOf(QLatin1Char('.')); dot >= 0) {
            const QString extension = library.mid(dot + 1);
            if (extension == QLatin1String("ocx") || extension == QLatin1String("sys") || extension == QLatin1String("dll"))
                library.truncate(dot);
        }
        const quint32 thunks = lookup ? lookup : firstThunk;
        for (int k = 0; k < 65536; ++k) {
            const qint64 thunkAt = pe.offsetOf(thunks + quint32(k * thunkSize));
            if (thunkAt < 0)
                break;
            const QByteArray raw = read(thunkAt, thunkSize);
            if (raw.size() < thunkSize)
                break;
            const quint64 value = pe.pe64 ? qFromLittleEndian<quint64>(raw.constData()) : pe.u32(raw, 0);
            if (value == 0)
                break;
            const bool byOrdinal = pe.pe64 ? (value >> 63) != 0 : (value >> 31) != 0;
            QString function;
            if (byOrdinal)
                function = ordinalName(dll, quint32(value & 0xFFFF));
            else
                function = QString::fromLatin1(pe.string(quint32(value & 0x7FFFFFFF) + 2));
            if (!function.isEmpty())
                parts << library + QLatin1Char('.') + function.toLower();
        }
    }
    if (parts.isEmpty())
        return {};
    return QString::fromLatin1(QCryptographicHash::hash(parts.join(QLatin1Char(',')).toLatin1(), QCryptographicHash::Md5).toHex());
}

QString richHeaderHash(const ByteReader &read, qint64 size)
{
    PeFile pe{read, size};
    if (!pe.open())
        return {};
    const QByteArray head = read(0, pe.optional);
    const qsizetype rich = head.indexOf("Rich", 0x80);
    if (rich < 0 || rich + 8 > head.size())
        return {};
    QByteArray data = head.mid(0x80, rich + 8 - 0x80);
    data.truncate(data.size() / 4 * 4);
    qsizetype richWord = -1;
    for (qsizetype i = 0; i + 4 <= data.size(); i += 4)
        if (data.mid(i, 4) == "Rich") {
            richWord = i;
            break;
        }
    if (richWord < 0 || richWord + 8 > data.size())
        return {};
    const QByteArray key = data.mid(richWord + 4, 4);
    QByteArray clear = data.first(data.indexOf("Rich"));
    for (qsizetype i = 0; i < clear.size(); ++i)
        clear[i] = char(clear[i] ^ key[i % 4]);
    return QString::fromLatin1(QCryptographicHash::hash(clear, QCryptographicHash::Md5).toHex());
}

} // namespace wplus
