#include "LhaArj.h"

#include "Lzh.h"

#include <QCoreApplication>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

QString damagedHeader()
{
    return tr("A header of the archive is damaged.");
}

// One file's own data: stored or one coder.
int addData(ArchiveListing &listing, qint64 offset, qint64 packed, qint64 size, PackedData::Method method,
            const QByteArray &properties = {}, const QString &unsupported = {})
{
    PackedData data;
    data.offset = offset;
    data.size = packed;
    data.coders.push_back({method, properties, size});
    data.unsupported = unsupported;
    listing.data.push_back(std::move(data));
    return int(listing.data.size()) - 1;
}

// ---------------------------------------------------------------- LZH

// The method's name without its dashes ("lh5") and how it unpacks.
struct LzhMethod
{
    QString name;
    bool directory = false;
    bool stored = false;
    int dictionaryBits = 0; // > 0: our LZH decoder
    int old = 0;            // > 0: LzhOldDecoder::Kind
};

LzhMethod lzhMethod(const QByteArray &id)
{
    LzhMethod method;
    method.name = QString::fromLatin1(id.mid(1, 3));
    if (id == "-lhd-")
        method.directory = true;
    else if (id == "-lh0-" || id == "-lz4-" || id == "-pm0-")
        method.stored = true;
    else if (id == "-lh4-")
        method.dictionaryBits = 12;
    else if (id == "-lh5-")
        method.dictionaryBits = 13;
    else if (id == "-lh6-")
        method.dictionaryBits = 15;
    else if (id == "-lh7-")
        method.dictionaryBits = 16;
    else if (id == "-lh1-")
        method.old = int(LzhOldDecoder::Kind::Lh1);
    else if (id == "-lzs-")
        method.old = int(LzhOldDecoder::Kind::Lzs);
    else if (id == "-lz5-")
        method.old = int(LzhOldDecoder::Kind::Lz5);
    return method;
}

// A path of LHA: '\' and 0xFF separate folders.
QString lzhPath(QByteArray bytes)
{
    bytes.replace('\xFF', '/');
    return cleanPath(decodeName(bytes), true);
}

} // namespace

bool isLzh(QByteArrayView head)
{
    if (head.size() < 22 || head[2] != '-' || head[3] != 'l' || (head[4] != 'h' && head[4] != 'z') || head[6] != '-')
        return false;
    const int level = uchar(head[20]);
    if (level > 3)
        return false;
    if (level <= 1) { // a checksum over the header after its first two bytes
        const int total = uchar(head[0]) + 2;
        if (total < 24 || total > head.size())
            return total >= 24;
        int sum = 0;
        for (int i = 2; i < total; ++i)
            sum += uchar(head[i]);
        return (sum & 0xFF) == uchar(head[1]);
    }
    return true;
}

void listLzh(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    qint64 at = 0;
    while (at < size && !cancelled) {
        const QByteArray head = read(at, 32);
        if (head.isEmpty() || head[0] == '\0')
            break; // the end mark
        if (!isLzh(head)) {
            listing.error = damagedHeader();
            break;
        }
        const int level = uchar(head[20]);
        const QByteArray id = head.mid(2, 5);
        qint64 packed = qint64(le(head, 7, 4));
        qint64 original = qint64(le(head, 11, 4));
        ArchiveEntry entry;
        entry.offset = at;
        QByteArray name;
        QByteArray folder;
        qint64 dataStart = 0;
        int sizeWidth = 2; // of the extended headers' sizes
        qint64 extStart = 0;
        qint64 extSize = 0;
        if (level <= 1) {
            const qint64 total = uchar(head[0]) + 2;
            const QByteArray header = read(at, total);
            const int nameLength = uchar(header[21]);
            if (header.size() < total || 22 + nameLength + 2 > total) {
                listing.error = damagedHeader();
                break;
            }
            name = header.mid(22, nameLength);
            entry.crc = quint32(le(header, 22 + nameLength, 2));
            entry.modified = dosTime(quint16(le(header, 17, 2)), quint16(le(header, 15, 2)));
            dataStart = at + total;
            if (level == 1) {
                extStart = at + total;
                extSize = qint64(le(header, total - 2, 2));
            }
        } else {
            sizeWidth = level == 2 ? 2 : 4;
            const qint64 total = level == 2 ? qint64(le(head, 0, 2)) : qint64(le(head, 24, 4));
            entry.crc = quint32(le(head, 21, 2));
            entry.modified = unixTime(qint64(le(head, 15, 4)));
            const qint64 first = level == 2 ? 24 : 28;
            extStart = at + first + sizeWidth;
            extSize = qint64(le(head, first, sizeWidth));
            dataStart = at + total;
            if (total < first + sizeWidth) {
                listing.error = damagedHeader();
                break;
            }
        }
        // Extended headers: type, data, the next one's size.
        qint64 extTotal = 0;
        bool broken = false;
        for (int guard = 0; extSize > 0 && guard < 256; ++guard) {
            if (extSize < 1 + sizeWidth || extSize > 65536) {
                broken = true;
                break;
            }
            const QByteArray ext = read(extStart, extSize);
            if (ext.size() < extSize) {
                broken = true;
                break;
            }
            const QByteArray data = ext.mid(1, ext.size() - 1 - sizeWidth);
            switch (uchar(ext[0])) {
            case 0x01: name = data; break;
            case 0x02: folder = data; break;
            case 0x41: // Windows times: created, modified, accessed
                if (data.size() >= 16)
                    if (const QDateTime t = fileTime(le(data, 8, 8)); t.isValid())
                        entry.modified = t;
                break;
            case 0x42: // 64-bit sizes
                if (data.size() >= 16) {
                    packed = qint64(le(data, 0, 8));
                    original = qint64(le(data, 8, 8));
                }
                break;
            case 0x54:
                if (data.size() >= 4)
                    entry.modified = unixTime(qint64(le(data, 0, 4)));
                break;
            default: break;
            }
            extTotal += extSize;
            extStart += extSize;
            extSize = qint64(le(ext, ext.size() - sizeWidth, sizeWidth));
        }
        if (broken) {
            listing.error = damagedHeader();
            break;
        }
        if (level == 1) { // the packed size counts the extended headers
            dataStart += extTotal;
            packed -= extTotal;
        }
        if (level == 2 && extStart > dataStart) // OS-9/68k LHA 2.01 counts its header 2 bytes short
            dataStart = extStart;
        if (packed < 0 || dataStart + packed > size) {
            listing.error = damagedHeader();
            break;
        }
        QString path = lzhPath(folder);
        const QString file = lzhPath(name);
        path = path.isEmpty() ? file : file.isEmpty() ? path : path + QLatin1Char('/') + file;
        entry.path = path;
        const LzhMethod method = lzhMethod(id);
        entry.method = method.name;
        if (method.directory) {
            entry.directory = true;
        } else {
            entry.size = original;
            entry.packedSize = packed;
            entry.hasCrc = true;
            entry.crc16 = true;
            if (method.stored)
                entry.data = addData(listing, dataStart, packed, original, PackedData::Method::Store);
            else if (method.dictionaryBits > 0)
                entry.data = addData(listing, dataStart, packed, original, PackedData::Method::Lzh,
                                     QByteArray(1, char(method.dictionaryBits)));
            else if (method.old > 0)
                entry.data = addData(listing, dataStart, packed, original, PackedData::Method::LzhOld,
                                     QByteArray(1, char(method.old)));
            else
                entry.data = addData(listing, dataStart, packed, original, PackedData::Method::Store, {},
                                     unsupportedMethod(entry.method));
        }
        if (!entry.path.isEmpty())
            listing.entries.push_back(entry);
        at = dataStart + packed;
    }
}

// ---------------------------------------------------------------- ARJ

namespace {

constexpr int kArjMaxHeader = 2600;

// The basic header at `at` (after 0x60 0xEA and its size), checked against its CRC-32; empty
// at the end of the archive (size 0) and `ok` false when it is damaged.
QByteArray arjHeader(const Reader &read, qint64 at, qint64 &next, bool &ok)
{
    ok = false;
    const QByteArray start = read(at, 4);
    if (start.size() < 4 || uchar(start[0]) != 0x60 || uchar(start[1]) != 0xEA)
        return {};
    const qint64 length = qint64(le(start, 2, 2));
    if (length == 0) {
        ok = true;
        next = at + 4;
        return {};
    }
    if (length > kArjMaxHeader)
        return {};
    const QByteArray header = read(at + 4, length + 4);
    if (header.size() < length + 4)
        return {};
    Crc32 crc;
    crc.add(header.constData(), length);
    if (crc.value() != quint32(le(header, length, 4)))
        return {};
    // Extended headers: a size, its bytes and their CRC-32, until a size of 0.
    qint64 ext = at + 4 + length + 4;
    for (int guard = 0; guard < 64; ++guard) {
        const qint64 extLength = qint64(le(read(ext, 2), 0, 2));
        ext += 2;
        if (extLength == 0)
            break;
        ext += extLength + 4;
    }
    next = ext;
    ok = true;
    return header.left(length);
}

QString cString(const QByteArray &bytes, qsizetype from)
{
    const qsizetype end = bytes.indexOf('\0', from);
    return decodeName(bytes.mid(from, end < 0 ? -1 : end - from));
}

} // namespace

bool isArj(QByteArrayView head)
{
    if (head.size() < 4 || uchar(head[0]) != 0x60 || uchar(head[1]) != 0xEA)
        return false;
    const qsizetype length = qsizetype(uchar(head[2]) | (uchar(head[3]) << 8));
    if (length < 30 || length > kArjMaxHeader)
        return false;
    if (head.size() < 4 + length + 4)
        return true; // nothing more to check here; the listing checks the CRC
    Crc32 crc;
    crc.add(head.data() + 4, length);
    const qsizetype c = 4 + length;
    return crc.value() == quint32(uchar(head[c]) | (uchar(head[c + 1]) << 8) | (uchar(head[c + 2]) << 16) | (quint32(uchar(head[c + 3])) << 24));
}

void listArj(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    qint64 at = 0;
    bool ok = false;
    const QByteArray main = arjHeader(read, at, at, ok);
    if (!ok || main.isEmpty()) {
        listing.error = damagedHeader();
        return;
    }
    if ((uchar(main[4]) & 0x01) != 0) // the archive is garbled as a whole
        listing.note = encryptedFile();
    while (at < size && !cancelled) {
        const qint64 headerAt = at;
        const QByteArray header = arjHeader(read, at, at, ok);
        if (!ok) {
            listing.error = damagedHeader();
            break;
        }
        if (header.isEmpty())
            break; // the end
        const int firstSize = uchar(header[0]);
        const int flags = uchar(header[4]);
        const int method = uchar(header[5]);
        const int type = uchar(header[6]);
        const qint64 packed = qint64(le(header, 12, 4));
        const qint64 original = qint64(le(header, 16, 4));
        if (firstSize < 30 || firstSize > header.size() || at + packed > size) {
            listing.error = damagedHeader();
            break;
        }
        const qint64 dataStart = at;
        at += packed;
        if (type == 4 || type == 5 || type == 2) // volume and chapter labels, comments
            continue;
        ArchiveEntry entry;
        entry.offset = headerAt;
        entry.path = cleanPath(cString(header, firstSize), true);
        entry.modified = dosTime(quint16(le(header, 10, 2)), quint16(le(header, 8, 2)));
        if (type == 3) {
            entry.directory = true;
        } else {
            entry.size = original;
            entry.packedSize = packed;
            entry.method = method == 0 ? QStringLiteral("Store") : QStringLiteral("ARJ %1").arg(method);
            entry.encrypted = (flags & 0x01) != 0;
            entry.hasCrc = !entry.encrypted;
            entry.crc = quint32(le(header, 20, 4));
            QString why;
            if (entry.encrypted)
                why = encryptedFile();
            else if ((flags & 0x0C) != 0) // continues in the next volume, or comes from the one before
                why = splitFile();
            else if (method > 4)
                why = unsupportedMethod(entry.method);
            const PackedData::Method coder = method == 0 ? PackedData::Method::Store
                                             : method == 4 ? PackedData::Method::ArjFastest : PackedData::Method::Lzh;
            entry.data = addData(listing, dataStart, packed, original, coder,
                                 coder == PackedData::Method::Lzh ? QByteArray(1, char(16)) : QByteArray(), why);
        }
        if (!entry.path.isEmpty())
            listing.entries.push_back(entry);
    }
}

} // namespace wplus::archives
