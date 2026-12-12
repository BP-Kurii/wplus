#include "ArchiveList.h"

#include "ArchiveData.h"
#include "DiscImage.h"
#include "LhaArj.h"
#include "Lz4.h"
#include "Lzx.h"
#include "Quantum.h"
#include "Bzip2.h"
#include "CompoundFile.h"
#include "Inflate.h"
#include "Lzma.h"
#include "SevenZip.h"
#include "Zstd.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <limits>
#include <memory>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

bool startsWith(QByteArrayView bytes, QByteArrayView magic)
{
    return bytes.size() >= magic.size() && bytes.first(magic.size()) == magic;
}

} // namespace

QDateTime dosTime(quint16 date, quint16 time)
{
    const QDate day(1980 + (date >> 9), (date >> 5) & 15, date & 31);
    const QTime clock(time >> 11, (time >> 5) & 63, (time & 31) * 2);
    return day.isValid() && clock.isValid() ? QDateTime(day, clock) : QDateTime();
}

QDateTime unixTime(qint64 seconds)
{
    return seconds > 0 ? QDateTime::fromSecsSinceEpoch(seconds) : QDateTime();
}

QDateTime fileTime(quint64 ticks) // 100 ns since 1601
{
    constexpr quint64 kEpoch = 116444736000000000ull;
    return ticks > kEpoch ? QDateTime::fromMSecsSinceEpoch(qint64((ticks - kEpoch) / 10000)) : QDateTime();
}

// A path as the list shows it: '/' between folders, none at the start or the end.
QString cleanPath(QString path, bool backslashes)
{
    if (backslashes)
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (path.startsWith(QLatin1String("./")))
        path.remove(0, 2);
    while (path.startsWith(QLatin1Char('/')))
        path.remove(0, 1);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    return path;
}

QString encryptedFile()
{
    return tr("The file is encrypted: it can only be unpacked with the password.");
}

QString unsupportedMethod(const QString &method)
{
    return tr("The file is packed with %1, which is not supported.").arg(method);
}

QString splitFile()
{
    return tr("The file continues in another part of the archive, which is not supported.");
}

namespace {

// ---------------------------------------------------------------- TAR

quint64 tarNumber(const char *field, int size)
{
    if (uchar(field[0]) & 0x80) { // base-256 (GNU) for large values
        quint64 value = uchar(field[0]) & 0x7F;
        for (int i = 1; i < size; ++i)
            value = (value << 8) | uchar(field[i]);
        return value;
    }
    quint64 value = 0;
    int i = 0;
    while (i < size && (field[i] == ' ' || field[i] == 0))
        ++i;
    for (; i < size && field[i] >= '0' && field[i] <= '7'; ++i)
        value = value * 8 + quint64(field[i] - '0');
    return value;
}

bool tarHeaderValid(const char *header)
{
    quint64 sum = 0;
    qint64 signedSum = 0;
    bool empty = true;
    for (int i = 0; i < 512; ++i) {
        const char c = i >= 148 && i < 156 ? ' ' : header[i];
        sum += uchar(c);
        signedSum += static_cast<signed char>(c);
        empty = empty && header[i] == 0;
    }
    if (empty)
        return false;
    const quint64 stored = tarNumber(header + 148, 8);
    return stored == sum || qint64(stored) == signedSum;
}

QByteArray tarField(const char *field, int size)
{
    return QByteArray(field, qsizetype(qstrnlen(field, uint(size))));
}

// What the TAR reader reads from: the file itself or the content of a GZIP file.
struct TarSource
{
    virtual ~TarSource() = default;
    virtual qint64 read(char *out, qint64 n) = 0;
    virtual bool skip(qint64 n) = 0;
    virtual qint64 offset() const = 0;   // of the next byte in the file; -1: compressed
    virtual qint64 consumed() const = 0; // bytes of the file read so far
    virtual QString error() const { return {}; }
    // After the end of the TAR: compressed data is read to its end, so its checksum is checked.
    virtual bool finish() { return true; }
};

struct FileTar : TarSource
{
    FileTar(const Reader &read, qint64 size)
        : in(read, 0, size)
    {
    }
    qint64 read(char *out, qint64 n) override { return in.read(out, n); }
    bool skip(qint64 n) override
    {
        if (n < 0 || in.position() + n > in.end()) // backwards would read the same headers forever
            return false;
        in.seek(in.position() + n);
        return true;
    }
    qint64 offset() const override { return in.position(); }
    qint64 consumed() const override { return in.position(); }
    ByteInput in;
};

// The content of a compressed file (GZIP, XZ, BZIP2). `position` tells how far the compressed
// data has been read.
struct DecoderTar : TarSource
{
    DecoderTar(std::unique_ptr<Decoder> decoder, std::function<qint64()> position, std::unique_ptr<ByteInput> input = {})
        : input(std::move(input))
        , decoder(std::move(decoder))
        , position(std::move(position))
    {
    }
    qint64 read(char *out, qint64 n) override
    {
        qint64 done = 0;
        while (done < n) {
            const qint64 got = decoder->read(out + done, n - done);
            if (got <= 0)
                break;
            done += got;
        }
        return done;
    }
    bool finish() override { return decoder->skip(std::numeric_limits<qint64>::max(), [] { return false; }) >= 0; }
    bool skip(qint64 n) override { return n >= 0 && decoder->skip(n, [] { return false; }) == n; }
    qint64 offset() const override { return -1; }
    qint64 consumed() const override { return position(); }
    QString error() const override { return decoder->error(); }

    std::unique_ptr<ByteInput> input; // what the decoder reads, if it does not hold it itself
    std::unique_ptr<Decoder> decoder;
    std::function<qint64()> position;
};

// A decoder for the content of a GZIP, XZ, BZIP2 or Zstandard file, and how far it has read.
std::unique_ptr<DecoderTar> compressedContent(ArchiveKind kind, const Reader &read, qint64 size)
{
    if (kind == ArchiveKind::Gzip) {
        auto gzip = std::make_unique<GzipStream>(read, size);
        GzipStream *raw = gzip.get();
        return std::make_unique<DecoderTar>(std::move(gzip), [raw] { return raw->compressedPosition(); });
    }
    if (kind == ArchiveKind::Xz) {
        auto xz = std::make_unique<XzStream>(read, size);
        XzStream *raw = xz.get();
        return std::make_unique<DecoderTar>(std::move(xz), [raw] { return raw->compressedPosition(); });
    }
    auto input = std::make_unique<ByteInput>(read, 0, size);
    ByteInput *raw = input.get();
    std::unique_ptr<Decoder> decoder;
    if (kind == ArchiveKind::Zstd)
        decoder = std::make_unique<ZstdDecoder>(*input);
    else if (kind == ArchiveKind::Lz4)
        decoder = std::make_unique<Lz4FrameDecoder>(*input);
    else
        decoder = std::make_unique<Bzip2Decoder>(*input);
    return std::make_unique<DecoderTar>(std::move(decoder), [raw] { return raw->position(); }, std::move(input));
}

QHash<QString, QString> paxRecords(const QByteArray &data)
{
    QHash<QString, QString> records;
    qsizetype at = 0;
    while (at < data.size()) {
        const qsizetype space = data.indexOf(' ', at);
        if (space < 0)
            break;
        bool ok = false;
        const qsizetype length = data.mid(at, space - at).toLongLong(&ok);
        if (!ok || length <= 0 || at + length > data.size())
            break;
        const QByteArray record = data.mid(space + 1, at + length - space - 1).chopped(1); // without "\n"
        const qsizetype equals = record.indexOf('=');
        if (equals > 0)
            records.insert(QString::fromUtf8(record.left(equals)), QString::fromUtf8(record.mid(equals + 1)));
        at += length;
    }
    return records;
}

// `data`: the PackedData of the TAR stream (the file, or its compressed content).
void listTar(TarSource &source, ArchiveListing &listing, const std::atomic_bool &cancelled,
             const std::function<void(qint64)> &progress, int data)
{
    QByteArray longName, longLink;
    QHash<QString, QString> pax;
    char header[512];
    qint64 reported = 0;
    qint64 position = 0; // in the TAR stream
    while (!cancelled) {
        const qint64 at = source.offset();
        const qint64 got = source.read(header, 512);
        position += std::max<qint64>(got, 0);
        if (got == 0)
            break; // no end blocks: the list is still complete
        if (got < 512) {
            listing.error = source.error().isEmpty() ? tr("The archive ends in the middle of an entry.") : source.error();
            break;
        }
        if (std::all_of(header, header + 512, [](char c) { return c == 0; }))
            break; // the end
        if (!tarHeaderValid(header)) {
            listing.error = tr("A header of the TAR archive is damaged.");
            break;
        }
        const char type = header[156];
        const qint64 size = qint64(tarNumber(header + 124, 12));
        constexpr qint64 kLargest = std::numeric_limits<qint64>::max() / 2; // padded sizes cannot overflow
        if (size < 0 || size > kLargest) { // base-256 sizes can be negative or overflow
            listing.error = tr("A header of the TAR archive is damaged.");
            break;
        }
        const qint64 padded = (size + 511) / 512 * 512;
        if (type == 'L' || type == 'K' || type == 'x' || type == 'g') { // names and attributes of the next entry
            QByteArray bytes(qsizetype(std::min<qint64>(size, 1 << 20)), Qt::Uninitialized);
            if (source.read(bytes.data(), bytes.size()) < bytes.size() || !source.skip(padded - bytes.size())) {
                listing.error = tr("The archive ends in the middle of an entry.");
                break;
            }
            position += padded;
            if (type == 'L')
                longName = tarField(bytes.constData(), int(bytes.size()));
            else if (type == 'K')
                longLink = tarField(bytes.constData(), int(bytes.size()));
            else if (type == 'x')
                pax = paxRecords(bytes);
            continue;
        }
        QByteArray name = tarField(header, 100);
        if (std::memcmp(header + 257, "ustar", 5) == 0 && header[345])
            name = tarField(header + 345, 155) + '/' + name;
        ArchiveEntry entry;
        entry.path = pax.contains(QStringLiteral("path")) ? pax.value(QStringLiteral("path"))
                                                           : decodeName(longName.isEmpty() ? name : longName);
        entry.link = pax.contains(QStringLiteral("linkpath")) ? pax.value(QStringLiteral("linkpath"))
                                                               : decodeName(longLink.isEmpty() ? tarField(header + 157, 100) : longLink);
        entry.directory = type == '5' || type == 'D' || entry.path.endsWith(QLatin1Char('/'));
        entry.path = cleanPath(entry.path, false);
        bool sizeOk = false;
        qint64 paxSize = pax.value(QStringLiteral("size")).toLongLong(&sizeOk);
        if (sizeOk && (paxSize < 0 || paxSize > kLargest)) {
            sizeOk = false;
            paxSize = 0;
        }
        entry.size = entry.directory ? -1 : sizeOk ? paxSize : size;
        const double paxTime = pax.value(QStringLiteral("mtime")).toDouble(&sizeOk);
        entry.modified = unixTime(sizeOk ? qint64(paxTime) : qint64(tarNumber(header + 136, 12)));
        entry.offset = at;
        if (at >= 0)
            entry.packedSize = entry.size;
        if (type == '1')
            entry.method = tr("Hard link");
        else if (type == '2')
            entry.method = tr("Link");
        longName.clear();
        longLink.clear();
        pax.clear();
        // The data after the header: its size from the header (a PAX size may be larger).
        const qint64 dataSize = sizeOk && paxSize > size ? (paxSize + 511) / 512 * 512 : padded;
        // Regular files have their content right after the header (sparse ones are not supported).
        if (!entry.directory && (type == '0' || type == '\0' || type == '7')) {
            entry.data = data;
            entry.dataOffset = position;
        }
        if (type != 'V' && !entry.path.isEmpty())
            listing.entries.push_back(entry);
        if (!source.skip(dataSize)) {
            listing.error = source.error().isEmpty() ? tr("The archive ends in the middle of an entry.") : source.error();
            break;
        }
        position += dataSize;
        if (progress && source.consumed() - reported > (1 << 20)) {
            reported = source.consumed();
            progress(reported);
        }
    }
    if (listing.error.isEmpty() && !cancelled && !source.finish())
        listing.error = source.error();
}

// ---------------------------------------------------------------- ZIP

QString zipMethod(int method)
{
    switch (method) {
    case 0: return tr("Store");
    case 1: return QStringLiteral("Shrink");
    case 6: return QStringLiteral("Implode");
    case 8: return QStringLiteral("Deflate");
    case 9: return QStringLiteral("Deflate64");
    case 12: return QStringLiteral("BZIP2");
    case 14: return QStringLiteral("LZMA");
    case 93: return QStringLiteral("Zstandard");
    case 95: return QStringLiteral("XZ");
    case 98: return QStringLiteral("PPMd");
    default: return tr("Method %1").arg(method);
    }
}

void listZip(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled,
             const std::function<void(qint64)> &progress)
{
    const qint64 tailSize = std::min<qint64>(size, 65535 + 22);
    const QByteArray tail = read(size - tailSize, tailSize);
    qsizetype found = -1;
    for (qsizetype i = tail.size() - 22; i >= 0; --i)
        if (tail[i] == 'P' && tail[i + 1] == 'K' && tail[i + 2] == 5 && tail[i + 3] == 6
            && i + 22 + qsizetype(le(tail, i + 20, 2)) <= tail.size()) {
            found = i;
            break;
        }
    if (found < 0) {
        listing.error = tr("The archive's directory is missing: the file is incomplete or damaged.");
        return;
    }
    const qint64 eocd = size - tailSize + found;
    qint64 directorySize = qint64(le(tail, found + 12, 4));
    qint64 directoryOffset = qint64(le(tail, found + 16, 4));
    qint64 directoryEnd = eocd;
    // ZIP64: the locator before the end record points to the ZIP64 end record, which directly
    // precedes it (written by the tools we know); its offset is not trusted (self-extracting).
    if (eocd >= 20 + 56) {
        const QByteArray locator = read(eocd - 20, 20);
        if (startsWith(locator, QByteArrayView("PK\x06\x07", 4))) {
            qint64 record = eocd - 20 - 56;
            QByteArray zip64 = read(record, 56);
            if (!startsWith(zip64, QByteArrayView("PK\x06\x06", 4))) {
                record = qint64(le(locator, 8, 8));
                zip64 = read(record, 56);
            }
            if (startsWith(zip64, QByteArrayView("PK\x06\x06", 4))) {
                directorySize = qint64(le(zip64, 40, 8));
                directoryOffset = qint64(le(zip64, 48, 8));
                directoryEnd = record;
            }
        }
    }
    // A program before the archive (self-extracting): the offsets count from the archive's start.
    const qint64 shift = directoryEnd - (directoryOffset + directorySize);
    if (shift < 0 || directorySize < 0) {
        listing.error = tr("The archive's directory is damaged.");
        return;
    }
    ByteInput in(read, directoryOffset + shift, directoryEnd);
    qint64 reported = 0;
    while (!cancelled) {
        const QByteArray header = in.read(46);
        if (header.size() < 46 || !startsWith(header, QByteArrayView("PK\x01\x02", 4)))
            break;
        const int versionMade = int(le(header, 4, 2));
        const int flags = int(le(header, 8, 2));
        int method = int(le(header, 10, 2));
        ArchiveEntry entry;
        entry.modified = dosTime(quint16(le(header, 14, 2)), quint16(le(header, 12, 2)));
        qint64 packed = qint64(le(header, 20, 4));
        qint64 unpacked = qint64(le(header, 24, 4));
        const QByteArray rawName = in.read(qint64(le(header, 28, 2)));
        const QByteArray extra = in.read(qint64(le(header, 30, 2)));
        in.read(qint64(le(header, 32, 2))); // the comment
        qint64 offset = qint64(le(header, 42, 4));
        const quint32 attributes = quint32(le(header, 38, 4));
        QString name = decodeName(rawName, flags & 0x800);
        entry.encrypted = flags & 1;
        for (qsizetype at = 0; at + 4 <= extra.size();) {
            const int id = int(le(extra, at, 2));
            const qsizetype length = qsizetype(le(extra, at + 2, 2));
            const QByteArray data = extra.mid(at + 4, length);
            at += 4 + length;
            if (id == 0x0001) { // ZIP64: the fields that did not fit, in this order
                qsizetype field = 0;
                if (unpacked == 0xFFFFFFFF && field + 8 <= data.size())
                    unpacked = qint64(le(data, field, 8)), field += 8;
                if (packed == 0xFFFFFFFF && field + 8 <= data.size())
                    packed = qint64(le(data, field, 8)), field += 8;
                if (offset == 0xFFFFFFFF && field + 8 <= data.size())
                    offset = qint64(le(data, field, 8));
            } else if (id == 0x5455 && data.size() >= 5 && (uchar(data[0]) & 1)) { // Unix time
                entry.modified = unixTime(qint64(le(data, 1, 4)));
            } else if (id == 0x000A && data.size() >= 32 && le(data, 4, 2) == 1) { // NTFS times
                entry.modified = fileTime(le(data, 8, 8));
            } else if (id == 0x7075 && data.size() > 5) { // the name in UTF-8, if it belongs to this name
                Crc32 crc;
                crc.add(rawName.constData(), rawName.size());
                if (quint32(le(data, 1, 4)) == crc.value())
                    name = QString::fromUtf8(data.mid(5));
            } else if (id == 0x9901 && data.size() >= 7) { // AES: the real method
                method = int(le(data, 5, 2));
                entry.encrypted = true;
            }
        }
        entry.directory = name.endsWith(QLatin1Char('/')) || name.endsWith(QLatin1Char('\\'))
                          || ((versionMade >> 8) == 0 && (attributes & 0x10));
        entry.path = cleanPath(name, true);
        entry.offset = offset + shift;
        if (!entry.directory) {
            entry.size = unpacked;
            entry.packedSize = packed;
            entry.method = zipMethod(method);
            entry.crc = quint32(le(header, 16, 4));
            entry.hasCrc = !entry.encrypted;
            PackedData data;
            data.offset = entry.offset;
            data.size = packed;
            data.zipHeader = true;
            using M = PackedData::Method;
            const qint64 out = unpacked;
            if (method == 0)
                data.coders = {{M::Store, {}, out}};
            else if (method == 8)
                data.coders = {{M::Deflate, {}, out}};
            else if (method == 12)
                data.coders = {{M::Bzip2, {}, out}};
            else if (method == 14) // bit 1: an end marker, else the size tells where it ends
                data.coders = {{M::ZipLzma, {}, (flags & 2) ? -1 : out}};
            else if (method == 95)
                data.coders = {{M::Xz, {}, out}};
            else if (method == 98) // PPMd variant I revision 1; its parameters lead the data
                data.coders = {{M::Ppmd8, {}, out}};
            else
                data.unsupported = unsupportedMethod(entry.method);
            if (entry.encrypted)
                data.unsupported = encryptedFile();
            entry.data = int(listing.data.size());
            listing.data.push_back(std::move(data));
        }
        if (!entry.path.isEmpty())
            listing.entries.push_back(entry);
        if (progress && in.position() - reported > (1 << 20)) {
            reported = in.position();
            progress(reported);
        }
    }
}

// ---------------------------------------------------------------- RAR

bool vint(const QByteArray &bytes, qsizetype &at, quint64 &value)
{
    value = 0;
    for (int shift = 0; shift < 70 && at < bytes.size(); shift += 7) {
        const uchar byte = uchar(bytes[at++]);
        value |= quint64(byte & 0x7F) << shift;
        if (!(byte & 0x80))
            return true;
    }
    return false;
}

QString rarMethod(int method)
{
    return method == 0 ? tr("Store") : QStringLiteral("RAR m%1").arg(method);
}

QString encryptedNames()
{
    return tr("The file names are encrypted: they can only be listed with the password.");
}

// A RAR file's data: stored ones we copy; RAR's own compression is not ours to unpack.
void addRarData(ArchiveListing &listing, ArchiveEntry &entry, qint64 at, qint64 length, int method, bool split)
{
    PackedData data;
    data.offset = at;
    data.size = length;
    data.coders = {{PackedData::Method::Store, {}, entry.size}};
    if (entry.encrypted)
        data.unsupported = encryptedFile();
    else if (split)
        data.unsupported = splitFile();
    else if (method != 0)
        data.unsupported = unsupportedMethod(entry.method);
    entry.data = int(listing.data.size());
    listing.data.push_back(std::move(data));
}

void listRar5(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    qint64 position = 8;
    while (position < size && !cancelled) {
        const QByteArray start = read(position, 7);
        qsizetype at = 4; // after the header's CRC
        quint64 headerSize = 0;
        if (start.size() < 5 || !vint(start, at, headerSize) || headerSize == 0 || headerSize > (1 << 21)) {
            listing.error = tr("The archive ends in the middle of an entry.");
            return;
        }
        const qint64 headerStart = position + at;
        const QByteArray header = read(headerStart, qint64(headerSize));
        if (header.size() < qsizetype(headerSize)) {
            listing.error = tr("The archive ends in the middle of an entry.");
            return;
        }
        qsizetype p = 0;
        quint64 type = 0, flags = 0, extraSize = 0, dataSize = 0;
        vint(header, p, type);
        vint(header, p, flags);
        if (flags & 1)
            vint(header, p, extraSize);
        if (flags & 2)
            vint(header, p, dataSize);
        const qint64 next = headerStart + qint64(headerSize) + qint64(dataSize);
        if (type == 1) { // main archive header
            quint64 archiveFlags = 0;
            vint(header, p, archiveFlags);
            if (archiveFlags & 1)
                listing.note = tr("This is one part of an archive in several files; only the files of this part are listed.");
        } else if (type == 4) { // the headers are encrypted
            listing.error = encryptedNames();
            return;
        } else if (type == 2) {
            quint64 fileFlags = 0, unpacked = 0, attributes = 0, compression = 0, host = 0, nameLength = 0;
            vint(header, p, fileFlags);
            vint(header, p, unpacked);
            vint(header, p, attributes);
            ArchiveEntry entry;
            if (fileFlags & 2) {
                entry.modified = unixTime(qint64(le(header, p, 4)));
                p += 4;
            }
            if (fileFlags & 4) {
                entry.crc = quint32(le(header, p, 4));
                entry.hasCrc = true;
                p += 4;
            }
            vint(header, p, compression);
            vint(header, p, host);
            vint(header, p, nameLength);
            entry.path = cleanPath(QString::fromUtf8(header.mid(p, qsizetype(nameLength))), false);
            entry.directory = fileFlags & 1;
            if (!entry.directory) {
                entry.size = (fileFlags & 8) ? -1 : qint64(unpacked);
                entry.packedSize = qint64(dataSize);
                entry.method = rarMethod(int((compression >> 7) & 7));
            }
            entry.offset = position;
            // The extra area: encryption and exact times.
            for (qsizetype e = header.size() - qsizetype(extraSize); e > 0 && e < header.size();) {
                quint64 recordSize = 0, recordType = 0;
                if (!vint(header, e, recordSize) || recordSize == 0)
                    break;
                const qsizetype recordEnd = e + qsizetype(recordSize);
                vint(header, e, recordType);
                if (recordType == 1) {
                    entry.encrypted = true;
                } else if (recordType == 3) {
                    quint64 timeFlags = 0;
                    vint(header, e, timeFlags);
                    if (timeFlags & 2)
                        entry.modified = (timeFlags & 1) ? unixTime(qint64(le(header, e, 4))) : fileTime(le(header, e, 8));
                }
                e = recordEnd;
            }
            if (!entry.directory && !entry.path.isEmpty())
                addRarData(listing, entry, headerStart + qint64(headerSize), qint64(dataSize), (compression >> 7) & 7,
                           flags & 0x18); // data continued from or in another volume
            if (!entry.path.isEmpty())
                listing.entries.push_back(entry);
        } else if (type == 5) {
            return; // the end
        }
        if (next <= position) {
            listing.error = tr("A header of the archive is damaged.");
            return;
        }
        position = next;
    }
}

// RAR 4 names in Unicode: the OEM name, a zero byte and the Unicode name packed against it.
QString rar4UnicodeName(const QByteArray &name, const QByteArray &packed)
{
    QString result;
    qsizetype in = 0;
    if (packed.isEmpty())
        return {};
    const uint high = uchar(packed[in++]);
    uint flags = 0;
    int flagBits = 0;
    const qsizetype maxLength = name.size() * 2 + 64;
    const auto at = [&](qsizetype i) { return i < packed.size() ? uint(uchar(packed[i])) : 0u; };
    while (in < packed.size() && result.size() < maxLength) {
        if (flagBits == 0) {
            flags = at(in++);
            flagBits = 8;
        }
        switch (flags >> 6) {
        case 0:
            result += QChar(char16_t(at(in++)));
            break;
        case 1:
            result += QChar(char16_t(at(in++) + (high << 8)));
            break;
        case 2:
            result += QChar(char16_t(at(in) + (at(in + 1) << 8)));
            in += 2;
            break;
        default: {
            uint length = at(in++);
            if (length & 0x80) {
                const uint correction = at(in++);
                for (length = (length & 0x7F) + 2; length > 0; --length) {
                    const qsizetype i = result.size();
                    result += QChar(char16_t(((uint(i < name.size() ? uchar(name[i]) : 0) + correction) & 0xFF) + (high << 8)));
                }
            } else {
                for (length += 2; length > 0; --length) {
                    const qsizetype i = result.size();
                    result += QChar(char16_t(i < name.size() ? uchar(name[i]) : 0));
                }
            }
        }
        }
        flags = (flags << 2) & 0xFF;
        flagBits -= 2;
    }
    return result;
}

void listRar4(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    qint64 position = 7;
    while (position + 7 <= size && !cancelled) {
        const QByteArray base = read(position, 11);
        if (base.size() < 7) { // the file ends sooner than the size said (an archive inside a program)
            listing.error = tr("A header of the archive is damaged.");
            return;
        }
        const int type = uchar(base[2]);
        const int flags = int(le(base, 3, 2));
        const qint64 headerSize = qint64(le(base, 5, 2));
        if (headerSize < 7) {
            listing.error = tr("A header of the archive is damaged.");
            return;
        }
        qint64 added = (flags & 0x8000) ? qint64(le(base, 7, 4)) : 0;
        if (type == 0x73) {
            if (flags & 0x80) {
                listing.error = encryptedNames();
                return;
            }
            if (flags & 1)
                listing.note = tr("This is one part of an archive in several files; only the files of this part are listed.");
        } else if (type == 0x74) {
            const QByteArray header = read(position, headerSize);
            qint64 packed = qint64(le(header, 7, 4));
            qint64 unpacked = qint64(le(header, 11, 4));
            const int host = int(le(header, 15, 1));
            qsizetype nameAt = 32;
            if (flags & 0x100) {
                packed |= qint64(le(header, 32, 4)) << 32;
                unpacked |= qint64(le(header, 36, 4)) << 32;
                nameAt = 40;
            }
            added = packed;
            QByteArray name = header.mid(nameAt, qsizetype(le(header, 26, 2)));
            QString path;
            if (flags & 0x200) {
                const qsizetype zero = name.indexOf('\0');
                path = zero >= 0 ? rar4UnicodeName(name.left(zero), name.mid(zero + 1)) : QString::fromUtf8(name);
            } else {
                path = decodeName(name);
            }
            ArchiveEntry entry;
            entry.directory = (flags & 0xE0) == 0xE0;
            entry.path = cleanPath(path, host != 3);
            entry.encrypted = flags & 4;
            entry.modified = dosTime(quint16(le(header, 22, 2)), quint16(le(header, 20, 2)));
            entry.offset = position;
            if (!entry.directory) {
                entry.size = unpacked;
                entry.packedSize = packed;
                const int method = std::max(0, int(le(header, 25, 1)) - 0x30);
                entry.method = rarMethod(method);
                entry.crc = quint32(le(header, 16, 4));
                entry.hasCrc = true;
                addRarData(listing, entry, position + headerSize, packed, method, flags & 3);
            }
            if (!entry.path.isEmpty())
                listing.entries.push_back(entry);
        } else if (type == 0x7B) {
            return; // the end
        }
        position += headerSize + added;
    }
}

// ---------------------------------------------------------------- CAB

void listCab(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    ByteInput in(read, 0, size);
    const QByteArray header = in.read(36);
    const qint64 filesAt = qint64(le(header, 16, 4));
    const int folders = int(le(header, 26, 2));
    const int files = int(le(header, 28, 2));
    const int flags = int(le(header, 30, 2));
    int folderReserve = 0;
    int dataReserve = 0;
    if (flags & 4) {
        const QByteArray reserve = in.read(4);
        folderReserve = int(le(reserve, 2, 1));
        dataReserve = int(le(reserve, 3, 1));
        in.seek(in.position() + qint64(le(reserve, 0, 2)));
    }
    const auto zeroTerminated = [&in] {
        QByteArray text;
        for (int c = in.get(); c > 0; c = in.get())
            text += char(c);
        return text;
    };
    for (int strings = ((flags & 1) ? 2 : 0) + ((flags & 2) ? 2 : 0); strings > 0; --strings)
        zeroTerminated(); // the cabinets before and after this one
    // Each folder: its data blocks, one after another, packed as one stream.
    std::vector<QString> methods;
    const int firstData = int(listing.data.size());
    for (int i = 0; i < folders; ++i) {
        const QByteArray folder = in.read(8);
        in.seek(in.position() + folderReserve);
        static const char *const kNames[] = {"", "MSZIP", "Quantum", "LZX"};
        const int kind = int(le(folder, 6, 2)) & 15;
        methods.push_back(kind == 0 ? tr("Store") : kind < 4 ? QString::fromLatin1(kNames[kind]) : tr("Method %1").arg(kind));
        PackedData data;
        data.offset = qint64(le(folder, 0, 4));
        const int windowBits = int(le(folder, 7, 1)) & 0x1F; // LZX and Quantum: the window's size
        QByteArray properties(4, '\0');
        properties[0] = char(le(folder, 4, 1));
        properties[1] = char(le(folder, 5, 1));
        properties[2] = char(dataReserve);
        properties[3] = char(windowBits);
        data.coders = {{kind == 1   ? PackedData::Method::CabMsZip
                        : kind == 2 ? PackedData::Method::CabQuantum
                        : kind == 3 ? PackedData::Method::CabLzx : PackedData::Method::CabStore, properties, -1}};
        if (kind > 3 || (kind == 3 && !LzxDecoder::validWindow(windowBits)) || (kind == 2 && !QuantumDecoder::validWindow(windowBits)))
            data.unsupported = unsupportedMethod(methods.back());
        listing.data.push_back(std::move(data));
    }
    in.seek(filesAt);
    for (int i = 0; i < files && !cancelled; ++i) {
        const qint64 at = in.position();
        const QByteArray file = in.read(16);
        if (file.size() < 16) {
            listing.error = tr("The archive ends in the middle of an entry.");
            return;
        }
        const int attributes = int(le(file, 14, 2));
        const QByteArray name = zeroTerminated();
        ArchiveEntry entry;
        entry.path = cleanPath((attributes & 0x80) ? QString::fromUtf8(name) : decodeName(name), true);
        entry.size = qint64(le(file, 0, 4));
        entry.modified = dosTime(quint16(le(file, 10, 2)), quint16(le(file, 12, 2)));
        const int folder = int(le(file, 8, 2));
        if (folder < int(methods.size())) {
            entry.method = methods[size_t(folder)];
            entry.data = firstData + folder;
            entry.dataOffset = qint64(le(file, 4, 4));
        } else
            listing.note = tr("Some files continue in the cabinet before or after this one.");
        entry.offset = at;
        listing.entries.push_back(entry);
    }
}

// ---------------------------------------------------------------- single compressed files

// The name of the one file inside a .gz/.xz/.bz2/.zst: the archive's name without its ending
// (pairs of ending and replacement: ".txz" becomes ".tar").
QString innerName(const QString &fileName, const std::vector<std::pair<QString, QString>> &endings)
{
    const QString base = fileName.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1);
    for (const auto &[ending, replacement] : endings)
        if (base.endsWith(ending, Qt::CaseInsensitive) && base.size() > ending.size())
            return base.chopped(ending.size()) + replacement;
    return base.isEmpty() ? tr("Content") : base;
}

// The unpacked size from the indexes at the end of each stream, last stream first.
qint64 xzSize(qint64 size, const Reader &read)
{
    qint64 end = size;
    quint64 total = 0;
    while (end > 0) {
        while (end >= 12 && read(end - 4, 4) == QByteArray(4, '\0'))
            end -= 4; // stream padding
        const QByteArray footer = read(end - 12, 12);
        if (footer.size() < 12 || footer.mid(10, 2) != "YZ")
            return -1;
        const qint64 indexSize = (qint64(le(footer, 4, 4)) + 1) * 4;
        const QByteArray index = read(end - 12 - indexSize, indexSize);
        if (index.isEmpty() || index[0] != 0)
            return -1;
        qsizetype at = 1;
        quint64 records = 0, blocks = 0;
        if (!vint(index, at, records))
            return -1;
        for (quint64 i = 0; i < records; ++i) {
            quint64 unpadded = 0, uncompressed = 0;
            if (!vint(index, at, unpadded) || !vint(index, at, uncompressed))
                return -1;
            total += uncompressed;
            blocks += (unpadded + 3) / 4 * 4;
        }
        // The stream before: its header (12 bytes), blocks, index, footer.
        end -= 12 + indexSize + qint64(blocks) + 12;
        if (end < 0)
            return -1;
    }
    return qint64(total);
}

qint64 zstdSize(qint64 size, const Reader &read, const std::atomic_bool &cancelled)
{
    ByteInput in(read, 0, size);
    qint64 total = 0;
    while (in.position() + 8 <= size && !cancelled) {
        const QByteArray magic = in.read(4);
        const quint32 value = quint32(le(magic, 0, 4));
        if ((value & 0xFFFFFFF0u) == 0x184D2A50u) { // skippable frame
            const QByteArray length = in.read(4);
            in.seek(in.position() + qint64(le(length, 0, 4)));
            continue;
        }
        if (value != 0xFD2FB528u)
            return -1;
        const int descriptor = in.get();
        if (descriptor < 0)
            return -1;
        const bool single = descriptor & 0x20;
        static const int kDictionary[] = {0, 1, 2, 4};
        const int contentFlag = descriptor >> 6;
        const int contentBytes = contentFlag == 0 ? (single ? 1 : 0) : 1 << contentFlag;
        in.seek(in.position() + (single ? 0 : 1) + kDictionary[descriptor & 3]);
        if (contentBytes == 0)
            return -1; // this frame does not say its size
        qint64 content = qint64(le(in.read(contentBytes), 0, contentBytes));
        if (contentBytes == 2)
            content += 256;
        total += content;
        for (bool last = false; !last;) { // the blocks, by their headers
            const QByteArray block = in.read(3);
            if (block.size() < 3)
                return -1;
            const quint32 bits = quint32(le(block, 0, 3));
            last = bits & 1;
            const int type = (bits >> 1) & 3;
            in.seek(in.position() + (type == 1 ? 1 : qint64(bits >> 3)));
        }
        if (descriptor & 4)
            in.seek(in.position() + 4); // checksum
    }
    return total;
}

// ---------------------------------------------------------------- programs

struct ProgramLayout
{
    qint64 overlay = -1;     // where the data after the last section starts
    qint64 certificate = -1; // the Authenticode signature at the end, if any
    qint64 resources = -1;   // the .rsrc section
    qint64 resourcesEnd = -1;
};

ProgramLayout programLayout(qint64 size, const Reader &read)
{
    ProgramLayout layout;
    const QByteArray dos = read(0, 64);
    // A DOS program (ARJ/LHA self-extractors): its image ends where its header says (pages of
    // 512 bytes, the last one partly used); what follows is the overlay.
    const auto dosOverlay = [&] {
        const qint64 pages = qint64(le(dos, 4, 2));
        const qint64 last = qint64(le(dos, 2, 2));
        const qint64 image = pages * 512 - (last > 0 && last < 512 ? 512 - last : 0);
        if (dos.startsWith("MZ") && image > 0 && image < size)
            layout.overlay = image;
        return layout;
    };
    const qint64 headerAt = qint64(le(dos, 0x3C, 4));
    if (headerAt <= 0 || headerAt > std::min<qint64>(size - 24, 1 << 20))
        return dosOverlay();
    const QByteArray header = read(headerAt, 24 + 240);
    if (!header.startsWith(QByteArrayView("PE\0\0", 4)))
        return dosOverlay();
    const int sections = int(le(header, 6, 2));
    const int optionalSize = int(le(header, 20, 2));
    const int directories = 24 + (le(header, 24, 2) == 0x20B ? 112 : 96); // PE32+ or PE32
    if (24 + optionalSize >= directories + 5 * 8) {
        const qint64 at = qint64(le(header, directories + 4 * 8, 4)); // the security directory: a file offset
        const qint64 length = qint64(le(header, directories + 4 * 8 + 4, 4));
        if (at > 0 && length > 0 && at + length <= size)
            layout.certificate = at;
    }
    const QByteArray table = read(headerAt + 24 + optionalSize, qint64(sections) * 40);
    qint64 end = 0;
    for (int i = 0; i < sections && (i + 1) * 40 <= table.size(); ++i) {
        const qint64 length = qint64(le(table, i * 40 + 16, 4));
        const qint64 at = qint64(le(table, i * 40 + 20, 4));
        end = std::max(end, at + length);
        if (table.mid(i * 40, 5) == ".rsrc") {
            layout.resources = at;
            layout.resourcesEnd = std::min(size, at + length);
        }
    }
    if (end > 0 && end < size)
        layout.overlay = end;
    return layout;
}

// What can start inside a program: an archive or the data of an installer.
enum class Embedded { None, Archive, Nsis, Inno };

struct Hit
{
    qint64 offset = -1;
    Embedded what = Embedded::None;
    ArchiveKind kind = ArchiveKind::None;
    qint64 length = -1; // known for CAB
};

// The first archive or installer data in [from, to); a CAB only with a sound header.
Hit findEmbedded(const Reader &read, qint64 from, qint64 to, qint64 limit, bool onlyCabinets, const std::atomic_bool &cancelled)
{
    struct Pattern
    {
        QByteArrayView bytes;
        Embedded what;
        ArchiveKind kind;
        int back; // the data starts so many bytes before the pattern
        bool (*check)(QByteArrayView head) = nullptr; // a sound header, for short patterns
    };
    static const Pattern kPatterns[] = {
        {QByteArrayView("MSCF\0\0\0\0", 8), Embedded::Archive, ArchiveKind::Cab, 0},
        {QByteArrayView("Rar!\x1A\x07\x01\x00", 8), Embedded::Archive, ArchiveKind::Rar5, 0},
        {QByteArrayView("Rar!\x1A\x07\x00", 7), Embedded::Archive, ArchiveKind::Rar4, 0},
        {QByteArrayView("7z\xBC\xAF\x27\x1C", 6), Embedded::Archive, ArchiveKind::SevenZip, 0},
        {QByteArrayView("\xEF\xBE\xAD\xDENullsoftInst", 16), Embedded::Nsis, ArchiveKind::None, 4},
        {QByteArrayView("Inno Setup Setup Data (", 23), Embedded::Inno, ArchiveKind::None, 0},
        {QByteArrayView("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8), Embedded::Archive, ArchiveKind::CompoundFile, 0},
        {QByteArrayView("\x60\xEA", 2), Embedded::Archive, ArchiveKind::Arj, 0, isArj},
        {QByteArrayView("-lh", 3), Embedded::Archive, ArchiveKind::Lzh, 2, isLzh},
        {QByteArrayView("-lz", 3), Embedded::Archive, ArchiveKind::Lzh, 2, isLzh},
    };
    constexpr qint64 kChunk = 1 << 20;
    for (qint64 at = from; at < to && !cancelled; at += kChunk) {
        const QByteArray chunk = read(at, std::min(kChunk + 32, to - at));
        Hit best;
        for (const Pattern &pattern : kPatterns) {
            if (onlyCabinets && pattern.kind != ArchiveKind::Cab)
                continue;
            for (qsizetype i = chunk.indexOf(pattern.bytes); i >= 0 && i < kChunk; i = chunk.indexOf(pattern.bytes, i + 1)) {
                const qint64 offset = at + i - pattern.back;
                if (best.offset >= 0 && offset >= best.offset)
                    break;
                if (pattern.check && (offset < from || !pattern.check(read(offset, 4096))))
                    continue;
                qint64 length = -1;
                if (pattern.kind == ArchiveKind::Cab) { // a sound header: version 1.3, size within the file
                    const QByteArray header = read(offset, 36);
                    length = qint64(le(header, 8, 4));
                    if (le(header, 24, 2) != 0x0103 || length < 36 || offset + length > limit || qint64(le(header, 16, 4)) >= length)
                        continue;
                }
                best.length = length; // an earlier hit of another kind replaces a cabinet with its length
                best.offset = offset;
                best.what = pattern.what;
                best.kind = pattern.kind;
                break;
            }
        }
        if (best.offset >= 0)
            return best;
    }
    return {};
}

// ---------------------------------------------------------------- NSIS installers
//
// After the program: a first header (flags, 0xDEADBEEF, "NullsoftInst", the header's length,
// the length of all that follows; NSISBI: that length in 64 bits, 36 bytes in all), then the
// installer's header (its compiled script) and the files' data, each block "length, data" (the
// top bit of the length: compressed; 32 bits, NSISBI 64). Solid installers compress all of it
// as one stream instead. The file list comes from the script: SetOutPath (CreateDir that sets
// the output folder) and File (ExtractFile) commands, in order. Shown, never run.

constexpr quint32 kNsisCreateDir = 11;
constexpr quint32 kNsisExtractFile = 20;

QString nsisMethod(const QByteArray &start);

// NSISBI's LZ4 has no mark: its first chunk ("size, LZ4 block") must decode on its own.
bool looksLikeNsisLz4(const Reader &read, qint64 at, qint64 end)
{
    const QByteArray head = read(at, 2);
    const qint64 size = qint64(le(head, 0, 2));
    if (head.size() < 2 || size < 2 || at + 2 + size > end)
        return false;
    const QByteArray chunk = read(at, 2 + size) + QByteArray(2, '\0'); // the chunk, then an end mark
    const Reader one = [chunk](qint64 offset, qint64 length) { return chunk.mid(qsizetype(offset), qsizetype(length)); };
    ByteInput input(one, 0, chunk.size());
    Lz4ChunkDecoder decoder(input);
    return decoder.skip(std::numeric_limits<qint64>::max(), [] { return false; }) > 0 && decoder.finished();
}

// The method of NSIS data starting at `at` (`end`: where the data may end at most).
QString nsisMethod(const Reader &read, qint64 at, qint64 end, bool bi)
{
    if (bi && looksLikeNsisLz4(read, at, end))
        return QStringLiteral("LZ4");
    return nsisMethod(read(at, 8));
}

QString nsisMethod(const QByteArray &start)
{
    const auto at = [&](int i) { return i < start.size() ? uchar(start[i]) : 0; };
    if (at(0) == 0x5D || ((at(0) == 0 || at(0) == 1) && at(1) == 0x5D)) // properties (after a filter flag)
        return QStringLiteral("LZMA");
    if (at(0) == 0x31) // NSIS's BZIP2 has no stream header, its first block starts with '1'
        return QStringLiteral("BZIP2");
    return QStringLiteral("Deflate");
}

// A decoder for NSIS data at the input's position (LZ4: NSISBI only). LZMA starts with its
// 5 property bytes, after a byte that says whether the x86 filter was used (solid installers).
PackedData::Method nsisCoder(const QString &method);

std::unique_ptr<Decoder> nsisDecoder(const QString &method, ByteInput &input)
{
    if (method != QLatin1String("Deflate") && method != QLatin1String("BZIP2") && method != QLatin1String("LZMA")
        && method != QLatin1String("LZ4"))
        return nullptr;
    QString error;
    return chainDecoder({{nsisCoder(method), {}, -1}}, input, error);
}

PackedData::Method nsisCoder(const QString &method)
{
    if (method == QLatin1String("BZIP2"))
        return PackedData::Method::NsisBzip2;
    if (method == QLatin1String("LZMA"))
        return PackedData::Method::NsisLzma;
    if (method == QLatin1String("LZ4"))
        return PackedData::Method::Lz4;
    return PackedData::Method::Deflate;
}

class NsisScript
{
public:
    NsisScript(QByteArray header, bool bi)
        : m_header(std::move(header))
        , m_width(bi ? 36 : 28)
    {
        m_entries = qsizetype(le(m_header, 4 + 2 * 8, 4));
        m_count = qsizetype(le(m_header, 4 + 2 * 8 + 4, 4));
        m_strings = qsizetype(le(m_header, 4 + 3 * 8, 4));
        m_unicode = m_strings + 1 < m_header.size() && m_header[m_strings] == 0 && m_header[m_strings + 1] == 0;
    }
    bool valid() const
    {
        return m_entries > 0 && m_strings > 0 && m_strings < m_header.size() && m_count >= 0
               && m_entries + qint64(m_count) * m_width <= m_header.size();
    }
    qsizetype count() const { return m_count; }
    quint32 parameter(qsizetype entry, int i) const { return quint32(le(m_header, m_entries + entry * m_width + 4 * i, 4)); }

    // A string of the script, its variables and folders as NSIS writes them ($INSTDIR ...).
    QString string(quint32 offset) const
    {
        QString out;
        qsizetype i = m_strings + qsizetype(offset) * (m_unicode ? 2 : 1);
        // The codes 1 (language string), 2 (shell folder), 3 (variable), 4 (skip: the next
        // character as it is); ANSI with two bytes after them (skip: one), Unicode with one unit
        // (its two bytes the same as in ANSI). Unicode forks of NSIS 2 used 0xE000-0xE003.
        constexpr uint lang = 1, shell = 2, var = 3, skip = 4;
        while (true) {
            uint c = character(i);
            if (c == 0)
                break;
            if (m_unicode && c >= 0xE000 && c <= 0xE003)
                c = c == 0xE000 ? skip : c == 0xE001 ? var : c == 0xE002 ? shell : lang;
            if (c > skip) {
                out += m_unicode ? QChar(char16_t(c)) : QChar::fromLatin1(char(c));
                continue;
            }
            uint b1 = 0, b2 = 0;
            if (m_unicode) {
                const uint unit = character(i);
                if (c == skip) {
                    out += QChar(char16_t(unit));
                    continue;
                }
                b1 = unit & 0xFF;
                b2 = unit >> 8;
            } else {
                b1 = character(i);
                if (c == skip) {
                    out += QChar::fromLatin1(char(b1));
                    continue;
                }
                b2 = character(i);
            }
            if (c == var)
                out += variable((b1 & 0x7F) | ((b2 & 0x7F) << 7));
            else if (c == shell)
                out += folder(b1, b2);
            else
                out += QStringLiteral("$(%1)").arg((b1 & 0x7F) | ((b2 & 0x7F) << 7));
        }
        return out;
    }

private:
    uint character(qsizetype &i) const // the next character (ANSI: byte, Unicode: UTF-16 unit); 0 at the end
    {
        if (i + (m_unicode ? 1 : 0) >= m_header.size())
            return 0;
        const uint c = m_unicode ? uint(le(m_header, i, 2)) : uchar(m_header[i]);
        i += m_unicode ? 2 : 1;
        return c;
    }
    static QString variable(uint n)
    {
        static const char *const kNames[] = {"CMDLINE", "INSTDIR", "OUTDIR", "EXEDIR", "LANGUAGE", "TEMP", "PLUGINSDIR",
                                             "EXEPATH", "EXEFILE", "HWNDPARENT", "_CLICK", "_OUTDIR"};
        if (n < 10)
            return QStringLiteral("$%1").arg(n);
        if (n < 20)
            return QStringLiteral("$R%1").arg(n - 10);
        if (n < 32)
            return QLatin1Char('$') + QLatin1String(kNames[n - 20]);
        return QStringLiteral("$var%1").arg(n - 32);
    }
    // Shell folders: two CSIDLs (all users, current user); with bit 7 a registry value (offset
    // of its name in the strings) such as ProgramFilesDir, bit 6 for the 64-bit view.
    QString folder(uint b1, uint b2) const
    {
        if (b1 & 0x80) {
            const QString value = string(b1 & 0x3F);
            const QString suffix = b1 & 0x40 ? QStringLiteral("64") : QString();
            if (value == QLatin1String("ProgramFilesDir"))
                return QStringLiteral("$PROGRAMFILES") + suffix;
            if (value == QLatin1String("CommonFilesDir"))
                return QStringLiteral("$COMMONFILES") + suffix;
            return QLatin1Char('$') + value;
        }
        static const QHash<uint, QString> kFolders = {
            {0x02, "$SMPROGRAMS"}, {0x17, "$SMPROGRAMS"}, {0x03, "$PROGRAMFILES"}, {0x04, "$QUICKLAUNCH"},
            {0x05, "$DOCUMENTS"}, {0x2E, "$DOCUMENTS"}, {0x06, "$FAVORITES"}, {0x1F, "$FAVORITES"},
            {0x07, "$SMSTARTUP"}, {0x18, "$SMSTARTUP"}, {0x08, "$RECENT"}, {0x09, "$SENDTO"},
            {0x0A, "$COMMONFILES"}, {0x0B, "$STARTMENU"}, {0x16, "$STARTMENU"}, {0x0D, "$MUSIC"},
            {0x35, "$MUSIC"}, {0x0E, "$VIDEOS"}, {0x37, "$VIDEOS"}, {0x10, "$DESKTOP"}, {0x19, "$DESKTOP"},
            {0x13, "$NETHOOD"}, {0x14, "$FONTS"}, {0x15, "$TEMPLATES"}, {0x2D, "$TEMPLATES"},
            {0x1A, "$APPDATA"}, {0x23, "$APPDATA"}, {0x1B, "$PRINTHOOD"}, {0x1C, "$LOCALAPPDATA"},
            {0x20, "$INTERNET_CACHE"}, {0x21, "$COOKIES"}, {0x22, "$HISTORY"}, {0x24, "$WINDIR"},
            {0x25, "$SYSDIR"}, {0x27, "$PICTURES"}, {0x36, "$PICTURES"}, {0x2F, "$ADMINTOOLS"},
            {0x30, "$ADMINTOOLS"}, {0x38, "$RESOURCES"}, {0x39, "$RESOURCES_LOCALIZED"}, {0x3B, "$CDBURN_AREA"}};
        for (const uint csidl : {b1, b2})
            if (const auto it = kFolders.constFind(csidl); it != kFolders.cend())
                return *it;
        return QStringLiteral("$SHELL%1").arg(b1);
    }

    QByteArray m_header;
    int m_width;
    qsizetype m_entries = 0;
    qsizetype m_count = 0;
    qsizetype m_strings = 0;
    bool m_unicode = false;
};

// "$INSTDIR\docs\.\a.txt" -> "$INSTDIR/docs/a.txt".
QString nsisPath(const QString &folder, const QString &name)
{
    QString full = name;
    if (full.startsWith(QLatin1String("$OUTDIR")))
        full = folder + full.mid(7);
    else if (!full.startsWith(QLatin1Char('$')) && !full.startsWith(QLatin1String("\\\\")) && full.indexOf(QLatin1Char(':')) != 1)
        full = folder + QLatin1Char('\\') + full;
    QStringList parts;
    for (const QString &part : full.split(QRegularExpression(QStringLiteral("[\\\\/]")), Qt::SkipEmptyParts)) {
        if (part == QLatin1String(".."))
            parts.isEmpty() ? void() : parts.removeLast();
        else if (part != QLatin1String("."))
            parts << part;
    }
    return parts.join(QLatin1Char('/'));
}

ArchiveListing listNsis(const Reader &read, qint64 at, qint64 end, const std::atomic_bool &cancelled,
                        const std::function<void(qint64)> &progress)
{
    ArchiveListing listing;
    const QByteArray first = read(at, 40);
    const qint64 headerLength = qint64(le(first, 20, 4));
    const bool bi = le(first, 28, 4) < 16 && le(first, 32, 4) == 0 && le(first, 24, 8) > 0 && at + qint64(le(first, 24, 8)) <= end + 8;
    listing.kind = bi ? ArchiveKind::NsisBi : ArchiveKind::Nsis;
    const int lengthSize = bi ? 8 : 4;
    const quint64 compressedBit = bi ? quint64(1) << 63 : quint64(1) << 31;
    const qint64 start = at + (bi ? 36 : 28);
    const qint64 dataEnd = std::min(end, at + qint64(bi ? le(first, 24, 8) : le(first, 24, 4)));
    const quint64 raw = le(read(start, lengthSize), 0, lengthSize);
    const qint64 length = qint64(raw & ~compressedBit);
    const bool compressed = raw & compressedBit;
    const QString damaged = tr("The installer's header is damaged.");
    const auto unsupported = [&](const QString &method) {
        listing.error = tr("The installer is compressed with %1; listing its files is not supported yet.").arg(method);
        return listing;
    };
    if (headerLength <= 0 || headerLength > (qint64(64) << 20)) {
        listing.error = damaged;
        return listing;
    }

    // The header: a block of its own, or the start of the solid stream that goes on with the
    // files. Which one: a block whose length fits and that unpacks to the header's length (the
    // first bytes of a solid stream can look like a length with 32 bits).
    QByteArray header;
    QString method;
    bool solid = true;
    if (!compressed && length == headerLength) {
        header = read(start + lengthSize, headerLength);
        solid = false;
    } else if (compressed && length >= 16 && start + lengthSize + length <= dataEnd) {
        method = nsisMethod(read, start + lengthSize, start + lengthSize + length, bi);
        ByteInput input(read, start + lengthSize, start + lengthSize + length);
        const std::unique_ptr<Decoder> decoder = nsisDecoder(method, input);
        if (!decoder)
            return unsupported(method);
        header.resize(qsizetype(headerLength));
        solid = !decoder->readExactly(header.data(), headerLength);
    }
    ByteInput solidInput(read, start, dataEnd);
    std::unique_ptr<Decoder> solidStream;
    if (solid) {
        method = nsisMethod(read, start, dataEnd, bi);
        solidStream = nsisDecoder(method, solidInput);
        if (!solidStream)
            return unsupported(method);
        char size[8];
        header.resize(qsizetype(headerLength));
        if (!solidStream->readExactly(size, lengthSize) || !solidStream->readExactly(header.data(), headerLength)) {
            listing.error = damaged;
            return listing;
        }
    }
    const NsisScript script(header, bi);
    if (header.size() != headerLength || !script.valid()) {
        listing.error = damaged;
        return listing;
    }

    // The script: each file once (plugins are often extracted again and again).
    QString folder = QStringLiteral("$INSTDIR");
    QSet<QPair<QString, qint64>> seen;
    for (qsizetype i = 0; i < script.count() && !cancelled; ++i) {
        const quint32 which = script.parameter(i, 0);
        if (which == kNsisCreateDir && script.parameter(i, 2) != 0) { // SetOutPath
            folder = script.string(script.parameter(i, 1));
        } else if (which == kNsisExtractFile) {
            ArchiveEntry entry;
            entry.path = nsisPath(folder, script.string(script.parameter(i, 2)));
            const qint64 offset = bi ? qint64(script.parameter(i, 3) | (quint64(script.parameter(i, 4)) << 32)) : script.parameter(i, 3);
            const int time = bi ? 5 : 4;
            if (script.parameter(i, time) != 0xFFFFFFFF || script.parameter(i, time + 1) != 0xFFFFFFFF)
                entry.modified = fileTime(script.parameter(i, time) | (quint64(script.parameter(i, time + 1)) << 32));
            entry.offset = offset; // for now: the offset in the data
            if (entry.path.isEmpty() || seen.contains({entry.path, offset}))
                continue;
            seen.insert({entry.path, offset});
            listing.entries.push_back(entry);
        }
    }

    // Sizes from the data blocks.
    if (solid) {
        // Walk the stream: "length, data" one after another, offsets counted after the header.
        std::vector<ArchiveEntry *> byOffset;
        for (ArchiveEntry &entry : listing.entries)
            byOffset.push_back(&entry);
        std::sort(byOffset.begin(), byOffset.end(), [](const ArchiveEntry *a, const ArchiveEntry *b) { return a->offset < b->offset; });
        qint64 position = 0;
        size_t next = 0;
        while (next < byOffset.size() && !cancelled) {
            char size[8];
            if (!solidStream->readExactly(size, lengthSize))
                break;
            const qint64 blockLength = qint64(le(QByteArray(size, lengthSize), 0, lengthSize) & ~compressedBit);
            for (; next < byOffset.size() && byOffset[next]->offset <= position; ++next)
                if (byOffset[next]->offset == position) {
                    byOffset[next]->size = blockLength;
                    byOffset[next]->data = 0;
                    // In the stream: the header's length and the header, then the blocks.
                    byOffset[next]->dataOffset = lengthSize + headerLength + position + lengthSize;
                }
            if (solidStream->skip(blockLength, [&] { return bool(cancelled); }) != blockLength)
                break;
            position += lengthSize + blockLength;
            if (progress)
                progress(solidInput.position());
        }
        for (ArchiveEntry &entry : listing.entries) {
            entry.method = method;
            entry.offset = -1; // inside the compressed stream
        }
        listing.data.push_back(PackedData{start, dataEnd - start, {{nsisCoder(method), {}, -1}}, -1, false, {}});
        if (next < byOffset.size() && !cancelled)
            listing.error = tr("The installer's data ends early.");
        return listing;
    }
    const qint64 data = start + lengthSize + length; // after the header's block
    for (ArchiveEntry &entry : listing.entries) {
        if (cancelled)
            break;
        entry.offset += data;
        const quint64 block = le(read(entry.offset, lengthSize), 0, lengthSize);
        entry.packedSize = qint64(block & ~compressedBit);
        if (entry.offset + lengthSize + entry.packedSize > dataEnd) {
            listing.error = tr("The installer's data ends early.");
            entry.packedSize = -1;
            continue;
        }
        entry.data = int(listing.data.size());
        listing.data.push_back(PackedData{entry.offset + lengthSize, entry.packedSize, {{PackedData::Method::Store, {}, -1}}, -1, false, {}});
        if (!(block & compressedBit)) {
            entry.size = entry.packedSize;
            entry.method = QStringLiteral("Store");
            continue;
        }
        if (method.isEmpty()) // the header was stored: the first compressed file tells
            method = nsisMethod(read, entry.offset + lengthSize, entry.offset + lengthSize + entry.packedSize, bi);
        entry.method = method;
        listing.data.back().coders[0].method = nsisCoder(method);
        ByteInput input(read, entry.offset + lengthSize, entry.offset + lengthSize + entry.packedSize);
        if (const std::unique_ptr<Decoder> decoder = nsisDecoder(method, input)) { // count the unpacked bytes
            const qint64 size = decoder->skip(std::numeric_limits<qint64>::max(), [&] { return bool(cancelled); });
            entry.size = decoder->finished() ? size : -1;
        }
        if (progress)
            progress(entry.offset);
    }
    return listing;
}

QString hexOffset(qint64 offset)
{
    return QStringLiteral("0x") + QString::number(offset, 16).toUpper();
}

ArchiveListing listProgram(const QString &fileName, qint64 size, const Reader &read, const std::atomic_bool &cancelled,
                           const std::function<void(qint64)> &progress)
{
    const ProgramLayout layout = programLayout(size, read);
    const qint64 end = layout.certificate > 0 ? layout.certificate : size; // a signature after the archive
    std::vector<std::pair<qint64, ArchiveListing>> found;
    QStringList notes;
    // A ZIP whose end closes the data (before the signature, if signed).
    const qint64 tailSize = std::min<qint64>(end, 65535 + 22);
    if (detectArchive({}, read(end - tailSize, tailSize)) == ArchiveKind::Zip) {
        ArchiveListing zip = listArchive(ArchiveKind::Zip, fileName, end, read, cancelled);
        if (!zip.entries.empty())
            found.emplace_back(0, std::move(zip)); // its offsets count from the file's start already
    }
    // After the program: one archive, or several one after another (WiX Burn's cabinets). Each
    // starts near where the one before ended (a self-extractor's settings come first), so only
    // the first MB is searched: a program with gigabytes of other data appended stays fast.
    const auto search = [&](qint64 from, qint64 to, bool onlyCabinets) {
        while (from < to && !cancelled) {
            const Hit hit = findEmbedded(read, from, std::min(to, from + (1 << 20)), end, onlyCabinets, cancelled);
            if (hit.offset < 0)
                return;
            if (hit.what == Embedded::Nsis) {
                found.emplace_back(hit.offset, listNsis(read, hit.offset, end, cancelled, progress));
                return;
            }
            if (hit.what == Embedded::Inno) {
                notes << tr("This is an Inno Setup installer; listing its files is not supported yet.");
                return;
            }
            const qint64 base = hit.offset;
            const qint64 length = hit.length > 0 ? hit.length : end - base;
            const Reader inner = [read, base](qint64 offset, qint64 count) { return read(base + offset, count); };
            ArchiveListing listing = listArchive(hit.kind, fileName, length, inner, cancelled);
            if (listing.entries.empty() && hit.kind != ArchiveKind::SevenZip) {
                from = base + 1; // no archive after all
                continue;
            }
            for (ArchiveEntry &entry : listing.entries)
                if (entry.offset >= 0)
                    entry.offset += base;
            for (PackedData &data : listing.data)
                if (data.inside < 0 && data.offset >= 0)
                    data.offset += base;
            found.emplace_back(base, std::move(listing));
            if (hit.length <= 0)
                return; // up to the end
            from = base + hit.length;
        }
    };
    if (found.empty() && layout.overlay > 0)
        search(layout.overlay, end, false);
    if (found.empty() && notes.isEmpty() && layout.resources > 0) // IExpress: a cabinet in the resources
        search(layout.resources, std::min(layout.resourcesEnd, layout.resources + (qint64(64) << 20)), true);

    ArchiveListing result;
    if (found.empty()) {
        if (!notes.isEmpty()) {
            result.kind = ArchiveKind::Program;
            result.note = notes.join(QLatin1Char('\n'));
        }
        return result;
    }
    if (found.size() == 1) {
        result = std::move(found[0].second);
        if (result.kind == ArchiveKind::Nsis || result.kind == ArchiveKind::NsisBi)
            return result; // the installer itself, not an archive in it
        if (found[0].first > 0)
            result.note = (result.note.isEmpty() ? QString() : result.note + QLatin1Char('\n'))
                          + tr("Inside the program, at offset %1.").arg(hexOffset(found[0].first));
        else
            result.note = (result.note.isEmpty() ? QString() : result.note + QLatin1Char('\n')) + tr("Inside the program.");
        return result;
    }
    // Several: each in a folder of its own.
    result.kind = ArchiveKind::Program;
    QStringList errors;
    for (auto &[base, listing] : found) {
        const QString folder = tr("%1 at offset %2").arg(kindName(listing.kind), hexOffset(base));
        ArchiveEntry root;
        root.path = folder;
        root.directory = true;
        root.offset = base;
        result.entries.push_back(root);
        const int firstData = int(result.data.size());
        for (PackedData &data : listing.data) {
            if (data.inside >= 0)
                data.inside += firstData;
            result.data.push_back(std::move(data));
        }
        for (ArchiveEntry &entry : listing.entries) {
            entry.path = folder + QLatin1Char('/') + entry.path;
            if (entry.data >= 0)
                entry.data += firstData;
            result.entries.push_back(std::move(entry));
        }
        if (!listing.error.isEmpty())
            errors << folder + QStringLiteral(": ") + listing.error;
        if (!listing.note.isEmpty())
            notes << listing.note;
    }
    result.note = notes.join(QLatin1Char('\n'));
    result.error = errors.join(QLatin1Char('\n'));
    return result;
}

} // namespace

bool mayHoldArchives(QByteArrayView head)
{
    return startsWith(head, QByteArrayView("MZ", 2));
}

ArchiveKind detectArchive(QByteArrayView head, QByteArrayView tail)
{
    if (startsWith(head, QByteArrayView("PK\x03\x04", 4)) || startsWith(head, QByteArrayView("PK\x05\x06", 4))
        || startsWith(head, QByteArrayView("PK\x07\x08", 4)))
        return ArchiveKind::Zip;
    if (startsWith(head, QByteArrayView("Rar!\x1A\x07\x01\x00", 8)))
        return ArchiveKind::Rar5;
    if (startsWith(head, QByteArrayView("Rar!\x1A\x07\x00", 7)))
        return ArchiveKind::Rar4;
    if (startsWith(head, QByteArrayView("MSCF\0\0\0\0", 8)))
        return ArchiveKind::Cab;
    if (startsWith(head, QByteArrayView("7z\xBC\xAF\x27\x1C", 6)))
        return ArchiveKind::SevenZip;
    if (startsWith(head, QByteArrayView("\xFD" "7zXZ\0", 6)))
        return ArchiveKind::Xz;
    if (startsWith(head, QByteArrayView("BZh", 3)) && head.size() >= 10 && head[3] >= '1' && head[3] <= '9'
        && head.sliced(4, 6) == QByteArrayView("\x31\x41\x59\x26\x53\x59", 6))
        return ArchiveKind::Bzip2;
    if (startsWith(head, QByteArrayView("\x28\xB5\x2F\xFD", 4)))
        return ArchiveKind::Zstd;
    // LZ4 frames (version 01 in the flags) and the legacy format of old lz4 programs.
    if (head.size() >= 7 && startsWith(head, QByteArrayView("\x04\x22\x4D\x18", 4)) && (uchar(head[4]) >> 6) == 1)
        return ArchiveKind::Lz4;
    if (head.size() >= 8 && startsWith(head, QByteArrayView("\x02\x21\x4C\x18", 4)))
        return ArchiveKind::Lz4;
    // Zstandard or LZ4 after skippable frames (metadata, e.g. of seekable or pzstd files).
    for (qsizetype at = 0; at + 8 <= head.size() && (uchar(head[at]) & 0xF0) == 0x50
                           && head.sliced(at + 1, 3) == QByteArrayView("\x2A\x4D\x18", 3);) {
        at += 8 + qsizetype(uchar(head[at + 4]) | (uchar(head[at + 5]) << 8) | (uchar(head[at + 6]) << 16)
                            | (qint64(uchar(head[at + 7])) << 24));
        if (at + 4 <= head.size() && head.sliced(at, 4) == QByteArrayView("\x28\xB5\x2F\xFD", 4))
            return ArchiveKind::Zstd;
        if (at + 4 <= head.size() && head.sliced(at, 4) == QByteArrayView("\x04\x22\x4D\x18", 4))
            return ArchiveKind::Lz4;
    }
    if (startsWith(head, QByteArrayView("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)))
        return ArchiveKind::CompoundFile;
    if (startsWith(head, QByteArrayView("\x1F\x8B\x08", 3)))
        return ArchiveKind::Gzip;
    if (isArj(head))
        return ArchiveKind::Arj;
    if (isLzh(head))
        return ArchiveKind::Lzh;
    if (isDiscImage(head))
        return ArchiveKind::Iso;
    if (head.size() >= 512 && tarHeaderValid(head.data()))
        return ArchiveKind::Tar;
    // A ZIP after a program (self-extracting): its end record closes the file.
    for (qsizetype i = tail.size() - 22; i >= 0; --i)
        if (tail[i] == 'P' && tail[i + 1] == 'K' && tail[i + 2] == 5 && tail[i + 3] == 6
            && i + 22 + qsizetype(uchar(tail[i + 20]) | (uchar(tail[i + 21]) << 8)) == tail.size()
            && (uchar(tail[i + 10]) | uchar(tail[i + 11])) != 0)
            return ArchiveKind::Zip;
    return ArchiveKind::None;
}

QString kindName(ArchiveKind kind)
{
    switch (kind) {
    case ArchiveKind::Zip: return QStringLiteral("ZIP");
    case ArchiveKind::Tar: return QStringLiteral("TAR");
    case ArchiveKind::TarGzip: return QStringLiteral("TAR + GZIP");
    case ArchiveKind::TarXz: return QStringLiteral("TAR + XZ");
    case ArchiveKind::TarBzip2: return QStringLiteral("TAR + BZIP2");
    case ArchiveKind::TarZstd: return QStringLiteral("TAR + Zstandard");
    case ArchiveKind::TarLz4: return QStringLiteral("TAR + LZ4");
    case ArchiveKind::Lz4: return QStringLiteral("LZ4");
    case ArchiveKind::Gzip: return QStringLiteral("GZIP");
    case ArchiveKind::Rar4: return QStringLiteral("RAR 4");
    case ArchiveKind::Rar5: return QStringLiteral("RAR 5");
    case ArchiveKind::Cab: return QStringLiteral("CAB");
    case ArchiveKind::SevenZip: return QStringLiteral("7z");
    case ArchiveKind::Xz: return QStringLiteral("XZ");
    case ArchiveKind::Bzip2: return QStringLiteral("BZIP2");
    case ArchiveKind::Zstd: return QStringLiteral("Zstandard");
    case ArchiveKind::Program: return tr("Program");
    case ArchiveKind::Nsis: return QStringLiteral("NSIS");
    case ArchiveKind::NsisBi: return QStringLiteral("NSISBI");
    case ArchiveKind::CompoundFile: return QStringLiteral("OLE");
    case ArchiveKind::Msi: return QStringLiteral("MSI");
    case ArchiveKind::Iso: return QStringLiteral("ISO");
    case ArchiveKind::Arj: return QStringLiteral("ARJ");
    case ArchiveKind::Lzh: return QStringLiteral("LZH");
    case ArchiveKind::None: break;
    }
    return {};
}

ArchiveListing listArchive(ArchiveKind kind, const QString &fileName, qint64 size, const Reader &read,
                           const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress)
{
    ArchiveListing listing;
    listing.kind = kind;
    switch (kind) {
    case ArchiveKind::Zip:
        listZip(size, read, listing, cancelled, progress);
        break;
    case ArchiveKind::Tar: {
        FileTar source(read, size);
        listing.data.push_back(PackedData{0, size, {{PackedData::Method::Store, {}, size}}, -1, false, {}});
        listTar(source, listing, cancelled, progress, 0);
        break;
    }
    case ArchiveKind::Gzip:
    case ArchiveKind::TarGzip:
    case ArchiveKind::Xz:
    case ArchiveKind::TarXz:
    case ArchiveKind::Bzip2:
    case ArchiveKind::TarBzip2:
    case ArchiveKind::Zstd:
    case ArchiveKind::TarZstd:
    case ArchiveKind::Lz4:
    case ArchiveKind::TarLz4: {
        const ArchiveKind outer = kind == ArchiveKind::TarGzip ? ArchiveKind::Gzip
                                  : kind == ArchiveKind::TarXz ? ArchiveKind::Xz
                                  : kind == ArchiveKind::TarBzip2 ? ArchiveKind::Bzip2
                                  : kind == ArchiveKind::TarZstd ? ArchiveKind::Zstd
                                  : kind == ArchiveKind::TarLz4 ? ArchiveKind::Lz4 : kind;
        listing.kind = outer;
        const PackedData::Method method = outer == ArchiveKind::Gzip ? PackedData::Method::Gzip
                                          : outer == ArchiveKind::Xz ? PackedData::Method::Xz
                                          : outer == ArchiveKind::Zstd ? PackedData::Method::Zstd
                                          : outer == ArchiveKind::Lz4 ? PackedData::Method::Lz4Frame : PackedData::Method::Bzip2;
        listing.data.push_back(PackedData{0, size, {{method, {}, -1}}, -1, false, {}});
        // A TAR inside? Its first header tells.
        const std::unique_ptr<DecoderTar> probe = compressedContent(outer, read, size);
        char first[512];
        const qint64 got = probe->read(first, 512);
        if (got < 0 || (got == 0 && !probe->decoder->finished())) {
            listing.error = probe->error();
            break;
        }
        if (got == 512 && tarHeaderValid(first)) {
            listing.kind = outer == ArchiveKind::Gzip ? ArchiveKind::TarGzip
                           : outer == ArchiveKind::Xz ? ArchiveKind::TarXz
                           : outer == ArchiveKind::Zstd ? ArchiveKind::TarZstd
                           : outer == ArchiveKind::Lz4 ? ArchiveKind::TarLz4 : ArchiveKind::TarBzip2;
            const std::unique_ptr<DecoderTar> source = compressedContent(outer, read, size);
            listTar(*source, listing, cancelled, progress, 0);
            break;
        }
        ArchiveEntry entry;
        entry.packedSize = size;
        entry.offset = 0;
        entry.data = 0;
        if (outer == ArchiveKind::Gzip) {
            auto *gzip = static_cast<GzipStream *>(probe->decoder.get());
            entry.path = gzip->name().isEmpty() ? innerName(fileName, {{QStringLiteral(".gz"), {}}, {QStringLiteral(".z"), {}}})
                                                : cleanPath(gzip->name(), true);
            entry.modified = unixTime(gzip->modified());
            const QByteArray end = read(size - 4, 4);
            entry.size = qint64(le(end, 0, 4)); // the size modulo 4 GB, of the last member
            entry.method = QStringLiteral("Deflate");
        } else if (outer == ArchiveKind::Xz) {
            entry.path = innerName(fileName, {{QStringLiteral(".txz"), QStringLiteral(".tar")}, {QStringLiteral(".xz"), {}}});
            entry.size = xzSize(size, read);
            entry.method = QStringLiteral("LZMA2");
        } else {
            if (outer == ArchiveKind::Lz4) {
                entry.path = innerName(fileName, {{QStringLiteral(".tlz4"), QStringLiteral(".tar")}, {QStringLiteral(".lz4"), {}}});
                entry.method = QStringLiteral("LZ4");
                entry.size = lz4ContentSize(read, size); // from the frame headers, if they say it
            } else if (outer == ArchiveKind::Zstd) {
                entry.path = innerName(fileName, {{QStringLiteral(".tzst"), QStringLiteral(".tar")}, {QStringLiteral(".zst"), {}}});
                entry.method = QStringLiteral("Zstandard");
                entry.size = zstdSize(size, read, cancelled); // from the frame headers, if they say it
            } else {
                entry.path = innerName(fileName, {{QStringLiteral(".tbz2"), QStringLiteral(".tar")},
                                                  {QStringLiteral(".tbz"), QStringLiteral(".tar")},
                                                  {QStringLiteral(".bz2"), {}}});
                entry.method = QStringLiteral("BZIP2");
            }
        }
        if (entry.size < 0) {
            // No size is stored: count it (with progress, it may take a while).
            qint64 total = got;
            std::vector<char> buffer(1 << 16);
            qint64 reported = 0;
            while (!cancelled) {
                const qint64 n = probe->read(buffer.data(), qint64(buffer.size()));
                if (n <= 0) {
                    if (n < 0)
                        listing.error = probe->error();
                    break;
                }
                total += n;
                if (progress && probe->consumed() - reported > (1 << 20)) {
                    reported = probe->consumed();
                    progress(reported);
                }
            }
            if (listing.error.isEmpty() && !cancelled)
                entry.size = total;
        }
        listing.entries.push_back(entry);
        break;
    }
    case ArchiveKind::Rar5:
        listRar5(size, read, listing, cancelled);
        break;
    case ArchiveKind::Rar4:
        listRar4(size, read, listing, cancelled);
        break;
    case ArchiveKind::Cab:
        listCab(size, read, listing, cancelled);
        break;
    case ArchiveKind::SevenZip:
        listSevenZip(size, read, listing, cancelled);
        break;
    case ArchiveKind::Iso:
        listDiscImage(size, read, listing, cancelled);
        break;
    case ArchiveKind::Arj:
        listArj(size, read, listing, cancelled);
        break;
    case ArchiveKind::Lzh:
        listLzh(size, read, listing, cancelled);
        break;
    case ArchiveKind::CompoundFile:
    case ArchiveKind::Msi:
        listing.kind = ArchiveKind::CompoundFile;
        listCompoundFile(size, read, listing, cancelled);
        break;
    case ArchiveKind::Program:
    case ArchiveKind::Nsis:
    case ArchiveKind::NsisBi:
        listing = listProgram(fileName, size, read, cancelled, progress);
        break;
    case ArchiveKind::None:
        break;
    }
    if (progress)
        progress(size);
    return listing;
}

} // namespace wplus::archives
