#include "DiscImage.h"

#include <QCoreApplication>
#include <QSet>
#include <QStringDecoder>
#include <QTimeZone>

#include <limits>

namespace wplus::archives {

namespace {

constexpr qint64 kSector = 2048;
constexpr int kMaxEntries = 2000000;
constexpr qint64 kMaxDirectory = qint64(64) << 20;
constexpr int kMaxDepth = 64;

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

QString piecesText()
{
    return tr("The file is stored in several pieces, which is not supported.");
}

QString unreadableUdfText()
{
    return tr("Its UDF file system cannot be read: the partition with its folders is damaged or of an unknown kind.");
}

QString damagedEntryText()
{
    return tr("The file's entry in the image is damaged.");
}

QString beyondEndText()
{
    return tr("The file's content lies beyond the end of the image: the image is incomplete.");
}

QString utf16be(const QByteArray &bytes)
{
    QString text;
    text.reserve(bytes.size() / 2);
    for (qsizetype i = 0; i + 1 < bytes.size(); i += 2)
        text.append(QChar(char16_t((uchar(bytes[i]) << 8) | uchar(bytes[i + 1]))));
    return text;
}

// A name for one path part: no '/' inside it.
QString pathPart(QString name)
{
    name.replace(QLatin1Char('/'), QLatin1Char('_'));
    name.remove(QChar(0));
    return name;
}

QString joined(const QString &prefix, const QString &name)
{
    return prefix.isEmpty() ? name : prefix + QLatin1Char('/') + name;
}

QDateTime withOffset(const QDate &day, const QTime &clock, int seconds)
{
    if (!day.isValid() || !clock.isValid())
        return {};
    return QDateTime(day, clock, QTimeZone::fromSecondsAheadOfUtc(seconds)).toLocalTime();
}

// ISO 9660's 7-byte time: years since 1900, month, day, hour, minute, second, offset in 15 minutes.
QDateTime isoTime(const QByteArray &b, qsizetype at)
{
    if (at + 7 > b.size() || b[at] == 0)
        return {};
    return withOffset(QDate(1900 + uchar(b[at]), uchar(b[at + 1]), uchar(b[at + 2])),
                      QTime(uchar(b[at + 3]), uchar(b[at + 4]), uchar(b[at + 5])), qint8(b[at + 6]) * 900);
}

// The 17-byte form: "YYYYMMDDHHMMSScc" and the offset.
QDateTime isoLongTime(const QByteArray &b, qsizetype at)
{
    if (at + 17 > b.size())
        return {};
    const auto number = [&](int from, int length) { return QByteArray(b.constData() + at + from, length).toInt(); };
    return withOffset(QDate(number(0, 4), number(4, 2), number(6, 2)), QTime(number(8, 2), number(10, 2), number(12, 2)),
                      qint8(b[at + 16]) * 900);
}

// UDF's 12-byte time: type and time zone in minutes, year, month, day, hour, minute, second ...
QDateTime udfTime(const QByteArray &b, qsizetype at)
{
    if (at + 12 > b.size())
        return {};
    const int typeAndZone = int(le(b, at, 2));
    int zone = typeAndZone & 0xFFF;
    if (zone & 0x800)
        zone -= 0x1000;
    const int offset = (typeAndZone >> 12) == 1 && zone != -2047 ? zone * 60 : 0;
    return withOffset(QDate(int(le(b, at + 2, 2)), uchar(b[at + 4]), uchar(b[at + 5])),
                      QTime(uchar(b[at + 6]), uchar(b[at + 7]), uchar(b[at + 8])), offset);
}

class Lister
{
public:
    Lister(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
        : m_size(size)
        , m_read(read)
        , m_listing(listing)
        , m_cancelled(cancelled)
    {
    }

    bool full() const { return m_cancelled || int(m_listing.entries.size()) >= kMaxEntries; }

    void addFolder(const QString &path, qint64 header, const QDateTime &modified)
    {
        ArchiveEntry entry;
        entry.path = path;
        entry.offset = header;
        entry.modified = modified;
        entry.directory = true;
        m_listing.entries.push_back(entry);
    }

    void addLink(const QString &path, qint64 header, const QDateTime &modified, const QString &target)
    {
        ArchiveEntry entry;
        entry.path = path;
        entry.offset = header;
        entry.modified = modified;
        entry.link = target;
        m_listing.entries.push_back(entry);
    }

    void addFile(const QString &path, qint64 header, const QDateTime &modified, qint64 at, qint64 length, QString unsupported)
    {
        ArchiveEntry entry;
        entry.path = path;
        entry.offset = header;
        entry.modified = modified;
        entry.size = length;
        entry.packedSize = length;
        entry.method = QStringLiteral("Store");
        if (unsupported.isEmpty() && (at < 0 || at + length > m_size))
            unsupported = beyondEndText();
        PackedData data;
        data.offset = std::max<qint64>(at, 0);
        data.size = length;
        data.coders.push_back({PackedData::Method::Store, {}, length});
        data.unsupported = unsupported;
        m_listing.data.push_back(std::move(data));
        entry.data = int(m_listing.data.size()) - 1;
        m_listing.entries.push_back(entry);
    }

    QByteArray read(qint64 offset, qint64 length) const { return m_read(offset, length); }

protected:
    qint64 m_size;
    const Reader &m_read;
    ArchiveListing &m_listing;
    const std::atomic_bool &m_cancelled;
};

// ---------------------------------------------------------------- ISO 9660

class Iso9660 : public Lister
{
public:
    using Lister::Lister;

    static qint64 blockSize(const QByteArray &descriptor)
    {
        const qint64 block = qint64(le(descriptor, 128, 2));
        return block == 2048 || block == 512 || block == 1024 ? block : kSector;
    }

    // Rock Ridge: "SP" in the system use area of the root's "." record; -1: none, else the
    // bytes to skip in each system use area.
    static int rockRidgeSkip(const QByteArray &descriptor, const Reader &read)
    {
        const QByteArray first = read(qint64(le(descriptor, 156 + 2, 4)) * blockSize(descriptor), 64);
        if (first.size() >= 41 && uchar(first[32]) == 1 && first.mid(34, 2) == "SP" && uchar(first[38]) == 0xBE
            && uchar(first[39]) == 0xEF)
            return uchar(first[40]);
        return -1;
    }
    static bool hasRockRidge(const QByteArray &descriptor, const Reader &read) { return rockRidgeSkip(descriptor, read) >= 0; }

    // `descriptor`: the primary or the Joliet volume descriptor.
    void list(const QByteArray &descriptor, bool joliet)
    {
        m_joliet = joliet;
        m_block = blockSize(descriptor);
        if (!joliet) {
            m_skip = rockRidgeSkip(descriptor, m_read);
            m_rockRidge = m_skip >= 0;
        }
        walk(qint64(le(descriptor, 156 + 2, 4)), qint64(le(descriptor, 156 + 10, 4)), {}, 0);
    }

private:
    // What Rock Ridge says about a record.
    struct Susp
    {
        QByteArray name;
        bool hasName = false;
        QByteArray link;
        bool hasLink = false;
        bool linkSeparator = false;
        QDateTime modified;
        bool relocated = false; // RE: shown where its CL record is
        qint64 child = -1;      // CL: a relocated folder
    };

    void parseSusp(const QByteArray &area, Susp &s, int depth)
    {
        qsizetype i = 0;
        qint64 ceBlock = -1;
        qint64 ceOffset = 0;
        qint64 ceLength = 0;
        while (i + 4 <= area.size()) {
            const QByteArray signature = area.mid(i, 2);
            const int length = uchar(area[i + 2]);
            if (length < 4 || i + length > area.size())
                break;
            const QByteArray data = area.mid(i + 4, length - 4);
            i += length;
            if (signature == "ST")
                break;
            if (signature == "NM" && !data.isEmpty()) {
                if ((uchar(data[0]) & 6) == 0) { // not "." or ".."
                    s.name += data.mid(1);
                    s.hasName = true;
                }
            } else if (signature == "SL" && !data.isEmpty()) {
                s.hasLink = true;
                for (qsizetype c = 1; c + 2 <= data.size();) {
                    const int flags = uchar(data[c]);
                    const int partLength = uchar(data[c + 1]);
                    const QByteArray part = data.mid(c + 2, partLength);
                    c += 2 + partLength;
                    if (flags & 8) { // the root
                        s.link = "/";
                        s.linkSeparator = false;
                        continue;
                    }
                    if (s.linkSeparator)
                        s.link += '/';
                    s.link += flags & 2 ? QByteArray(".") : flags & 4 ? QByteArray("..") : part;
                    s.linkSeparator = (flags & 1) == 0;
                }
            } else if (signature == "TF" && !data.isEmpty()) {
                const int flags = uchar(data[0]);
                const int width = flags & 0x80 ? 17 : 7;
                qsizetype at = 1;
                for (int bit = 1; bit <= 64; bit <<= 1) {
                    if (!(flags & bit))
                        continue;
                    if (bit == 2)
                        s.modified = width == 17 ? isoLongTime(data, at) : isoTime(data, at);
                    at += width;
                }
            } else if (signature == "RE") {
                s.relocated = true;
            } else if (signature == "CL" && data.size() >= 4) {
                s.child = qint64(le(data, 0, 4));
            } else if (signature == "CE" && data.size() >= 24) {
                ceBlock = qint64(le(data, 0, 4));
                ceOffset = qint64(le(data, 8, 4));
                ceLength = qint64(le(data, 16, 4));
            }
        }
        if (ceBlock >= 0 && depth < 8 && ceLength > 0 && ceLength <= 65536)
            parseSusp(read(ceBlock * m_block + ceOffset, ceLength), s, depth + 1);
    }

    QString nameOf(const QByteArray &bytes, const Susp &s) const
    {
        if (m_rockRidge && s.hasName)
            return decodeName(s.name);
        QString name = m_joliet ? utf16be(bytes) : QString::fromLatin1(bytes);
        if (const qsizetype semicolon = name.lastIndexOf(QLatin1Char(';')); semicolon > 0)
            name.truncate(semicolon); // the version: ";1"
        if (!m_joliet && name.endsWith(QLatin1Char('.')))
            name.chop(1); // "README." without an extension
        return name;
    }

    void walk(qint64 extent, qint64 length, const QString &prefix, int depth)
    {
        if (depth > kMaxDepth || m_seen.contains(extent) || full())
            return;
        m_seen.insert(extent);
        const qint64 base = extent * m_block;
        const QByteArray directory = read(base, std::min(length, kMaxDirectory));
        struct Pending
        {
            QString path;
            qint64 header = 0;
            qint64 at = 0;
            qint64 size = 0;
            qint64 next = 0;
            bool contiguous = true;
            QDateTime modified;
        } pending;
        bool hasPending = false;
        qsizetype i = 0;
        while (i < directory.size() && !full()) {
            const int recordLength = uchar(directory[i]);
            if (recordLength == 0) { // the rest of this block is unused
                i = (i / m_block + 1) * m_block;
                continue;
            }
            if (recordLength < 34 || i + recordLength > directory.size())
                break;
            const QByteArray record = directory.mid(i, recordLength);
            const qint64 header = base + i;
            i += recordLength;
            const qint64 start = qint64(le(record, 2, 4));
            const qint64 extended = uchar(record[1]);
            const qint64 dataLength = qint64(le(record, 10, 4));
            const int flags = uchar(record[25]);
            const int nameLength = uchar(record[32]);
            const QByteArray nameBytes = record.mid(33, nameLength);
            if (nameLength == 1 && (nameBytes[0] == '\0' || nameBytes[0] == '\1'))
                continue; // "." and ".."
            if (flags & 4)
                continue; // an associated file (Mac resource forks)
            Susp s;
            if (m_rockRidge)
                parseSusp(record.mid(33 + nameLength + (nameLength % 2 == 0 ? 1 : 0) + m_skip), s, 0);
            if (s.relocated)
                continue;
            const QString name = pathPart(nameOf(nameBytes, s));
            if (name.isEmpty())
                continue;
            const QString path = joined(prefix, name);
            const QDateTime modified = s.modified.isValid() ? s.modified : isoTime(record, 18);
            if ((flags & 2) || s.child >= 0) {
                addFolder(path, header, modified);
                qint64 childLength = dataLength;
                const qint64 child = s.child >= 0 ? s.child : start;
                if (s.child >= 0) // the relocated folder's own "." record has its length
                    childLength = qint64(le(read(child * m_block, 34), 10, 4));
                walk(child, childLength, path, depth + 1);
                continue;
            }
            if (s.hasLink) {
                addLink(path, header, modified, decodeName(s.link));
                continue;
            }
            const qint64 at = (start + extended) * m_block;
            if ((flags & 0x80) || hasPending) { // a file in several extents (over 4 GB)
                if (!hasPending) {
                    pending = Pending{path, header, at, 0, start, true, modified};
                    hasPending = true;
                }
                if (start != pending.next)
                    pending.contiguous = false;
                pending.size += dataLength;
                pending.next = start + (dataLength + m_block - 1) / m_block;
                if (flags & 0x80)
                    continue;
                hasPending = false;
                addFile(pending.path, pending.header, pending.modified, pending.at, pending.size,
                        pending.contiguous ? QString() : piecesText());
                continue;
            }
            addFile(path, header, modified, at, dataLength, {});
        }
    }

    qint64 m_block = kSector;
    bool m_joliet = false;
    bool m_rockRidge = false;
    int m_skip = 0;
    QSet<qint64> m_seen;
};

// ---------------------------------------------------------------- UDF

bool udfTag(const QByteArray &bytes, int id, qsizetype at = 0)
{
    if (at + 16 > bytes.size() || int(le(bytes, at, 2)) != id)
        return false;
    int sum = 0;
    for (qsizetype i = 0; i < 16; ++i)
        if (i != 4)
            sum += uchar(bytes[at + i]);
    return (sum & 0xFF) == uchar(bytes[at + 4]);
}

// OSTA compressed Unicode: 8 (one byte per character) or 16 (UTF-16 big-endian).
QString ostaText(const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return {};
    const int kind = uchar(bytes[0]);
    if (kind == 16 || kind == 255)
        return utf16be(bytes.mid(1));
    return QString::fromLatin1(bytes.mid(1));
}

class Udf : public Lister
{
public:
    using Lister::Lister;

    // False (and nothing listed) when it is no UDF this reader knows; `why` may say more.
    bool list(QString &why)
    {
        QByteArray anchor = read(256 * kSector, kSector);
        if (!udfTag(anchor, 2))
            anchor = read((m_size / kSector - 1) * kSector, kSector);
        if (!udfTag(anchor, 2))
            return false;
        const qint64 vdsLength = qint64(le(anchor, 16, 4));
        const qint64 vdsAt = qint64(le(anchor, 20, 4));
        QHash<int, qint64> partitionStart; // partition number -> first sector
        QByteArray logical;
        for (qint64 s = 0; s < std::min<qint64>(vdsLength / kSector, 64); ++s) {
            const QByteArray d = read((vdsAt + s) * kSector, kSector);
            const int id = int(le(d, 0, 2));
            if (udfTag(d, 5))
                partitionStart.insert(int(le(d, 22, 2)), qint64(le(d, 188, 4)));
            else if (udfTag(d, 6))
                logical = read((vdsAt + s) * kSector, 440 + qint64(le(d, 264, 4)));
            else if (id == 8 || id == 0)
                break;
        }
        if (logical.size() < 440 || partitionStart.isEmpty())
            return false;
        m_block = qint64(le(logical, 212, 4));
        if (m_block < 512 || m_block > 4096)
            return false;
        // Partition maps: physical (type 1); of type 2 sparable (read like a physical one: an
        // image holds the packets where they belong), metadata (UDF 2.50 on: blocks of the
        // metadata file, or its mirror) and virtual (CD-R/DVD-R: a table, the VAT, at the end).
        struct Pending
        {
            int map;
            int physical; // partition number
            quint32 file;
            quint32 mirror;
            bool virtualTable;
        };
        std::vector<Pending> pending;
        const int maps = int(le(logical, 268, 4));
        qsizetype at = 440;
        for (int i = 0; i < maps && i < 64 && at + 2 <= logical.size(); ++i) {
            const int type = uchar(logical[at]);
            const int length = uchar(logical[at + 1]);
            const QByteArray kind = type == 2 ? logical.mid(at + 5, 23) : QByteArray();
            const int number = int(le(logical, at + (type == 2 ? 38 : 4), 2));
            m_partitions.push_back(-1);
            m_mapped.emplace_back();
            if ((type == 1 || kind.startsWith("*UDF Sparable Partition")) && partitionStart.contains(number))
                m_partitions.back() = partitionStart.value(number) * kSector;
            else if (kind.startsWith("*UDF Metadata Partition"))
                pending.push_back({i, number, quint32(le(logical, at + 40, 4)), quint32(le(logical, at + 44, 4)), false});
            else if (kind.startsWith("*UDF Virtual Partition"))
                pending.push_back({i, number, 0, 0, true});
            if (length <= 0)
                break;
            at += length;
        }
        for (const Pending &p : pending) {
            int physical = -1;
            for (int i = 0; i < int(m_partitions.size()); ++i)
                if (m_partitions[size_t(i)] >= 0 && m_partitions[size_t(i)] == partitionStart.value(p.physical, -2) * kSector)
                    physical = i;
            if (physical < 0)
                continue;
            if (p.virtualTable)
                virtualTable(p.map, physical);
            else
                for (const quint32 location : {p.file, p.mirror})
                    if (metadataFile(p.map, physical, location))
                        break;
        }
        const qint64 fsdAt = address(int(le(logical, 256, 2)), quint32(le(logical, 252, 4)));
        if (fsdAt < 0) {
            why = unreadableUdfText();
            return false;
        }
        const QByteArray fsd = read(fsdAt, 512);
        if (!udfTag(fsd, 256))
            return false;
        const Icb root = readIcb(int(le(fsd, 408, 2)), quint32(le(fsd, 404, 4)));
        if (!root.ok || root.fileType != 4)
            return false;
        walk(root, {}, 0);
        return true;
    }

private:
    struct Extent
    {
        qint64 at;
        qint64 length;
    };
    struct Icb
    {
        bool ok = false;
        qint64 at = -1;
        int fileType = 0;
        qint64 size = 0;
        QDateTime modified;
        bool embedded = false;
        qint64 embeddedAt = 0;
        bool sparse = false;
        std::vector<Extent> extents;
    };

    // Where a block of a partition is in the image; `run`: how many bytes follow it there
    // (mapped partitions are in pieces).
    qint64 address(int partition, quint32 block, qint64 *run = nullptr) const
    {
        if (partition < 0 || partition >= int(m_partitions.size()))
            return -1;
        const Mapping &map = m_mapped[size_t(partition)];
        if (!map.table.empty()) { // virtual: one block each, runs where the table counts up
            if (block >= map.table.size())
                return -1;
            if (run) {
                size_t end = block + 1;
                while (end < map.table.size() && map.table[end] == map.table[end - 1] + 1)
                    ++end;
                *run = qint64(end - block) * m_block;
            }
            return map.base + qint64(map.table[block]) * m_block;
        }
        if (!map.extents.empty()) { // metadata: the metadata file's extents one after another
            qint64 offset = qint64(block) * m_block;
            for (const Extent &extent : map.extents) {
                if (offset < extent.length) {
                    if (run)
                        *run = extent.length - offset;
                    return extent.at + offset;
                }
                offset -= extent.length;
            }
            return -1;
        }
        if (m_partitions[size_t(partition)] < 0)
            return -1;
        if (run)
            *run = std::numeric_limits<qint64>::max() / 4;
        return m_partitions[size_t(partition)] + qint64(block) * m_block;
    }

    // The metadata partition `map` from the metadata file (or its mirror) at `location` of
    // partition reference `physical`.
    bool metadataFile(int map, int physical, quint32 location)
    {
        if (location == 0xFFFFFFFF)
            return false;
        const Icb icb = readIcb(physical, location);
        if (!icb.ok || icb.embedded || icb.sparse || icb.extents.empty() || (icb.fileType != 250 && icb.fileType != 251))
            return false;
        for (const Extent &extent : icb.extents)
            if (extent.at < 0 || extent.at + extent.length > m_size)
                return false;
        m_mapped[size_t(map)].extents = icb.extents;
        return true;
    }

    // The virtual partition `map`: the VAT is in the last recorded block (of the image, or of the
    // last session's sectors); its file entry has type 248 (UDF 2.00 on) or is a plain file
    // ending in "*UDF Virtual Alloc Tbl" (UDF 1.50).
    void virtualTable(int map, int physical)
    {
        const qint64 base = m_partitions[size_t(physical)];
        for (qint64 last = m_size / m_block - 1, tries = 0; last > 0 && tries < 16; --last, ++tries) {
            const qint64 at = last * m_block;
            if (at < base)
                break;
            const QByteArray e = read(at, m_block);
            if (!udfTag(e, 261) && !udfTag(e, 266))
                continue;
            const Icb icb = readIcb(physical, quint32((at - base) / m_block));
            if (!icb.ok || icb.size < 4 || icb.size > 64 * 1024 * 1024)
                continue;
            const QByteArray bytes = content(icb, icb.size);
            qsizetype from = 0;
            qsizetype to = bytes.size();
            if (icb.fileType == 248 && bytes.size() >= 152) {
                from = qsizetype(le(bytes, 0, 2));
            } else if (bytes.size() >= 36 && bytes.mid(bytes.size() - 36 + 1, 22) == "*UDF Virtual Alloc Tbl") {
                to = bytes.size() - 36;
            } else {
                continue;
            }
            if (from > to)
                continue;
            Mapping &mapping = m_mapped[size_t(map)];
            mapping.base = base;
            for (qsizetype i = from; i + 4 <= to; i += 4)
                mapping.table.push_back(quint32(le(bytes, i, 4)));
            return;
        }
    }

    void parseAds(const QByteArray &bytes, int type, int partition, Icb &icb, int depth)
    {
        const int width = type == 0 ? 8 : 16;
        for (qsizetype i = 0; i + width <= bytes.size(); i += width) {
            const quint32 raw = quint32(le(bytes, i, 4));
            const qint64 length = raw & 0x3FFFFFFF;
            const int kind = int(raw >> 30);
            if (length == 0)
                break;
            const quint32 block = quint32(le(bytes, i + 4, 4));
            const int ref = type == 1 ? int(le(bytes, i + 8, 2)) : partition;
            if (kind == 3) { // the descriptors continue elsewhere
                const QByteArray next = read(address(ref, block), std::min<qint64>(length, 65536));
                if (depth < 64 && udfTag(next, 258))
                    parseAds(next.mid(24, qsizetype(le(next, 20, 4))), type, ref, icb, depth + 1);
                break;
            }
            if (kind != 0) { // allocated or not, but not recorded: reads as zeros
                icb.sparse = true;
                continue;
            }
            // Split where a mapped partition's pieces end.
            for (qint64 done = 0; done < length;) {
                qint64 run = 0;
                const qint64 where = address(ref, block + quint32(done / m_block), &run);
                const qint64 part = where < 0 ? length - done : std::min(length - done, run);
                icb.extents.push_back({where, part});
                if (where < 0)
                    break;
                done += part;
            }
        }
    }

    Icb readIcb(int partition, quint32 block)
    {
        Icb icb;
        icb.at = address(partition, block);
        if (icb.at < 0)
            return icb;
        const QByteArray e = read(icb.at, m_block);
        const bool extended = udfTag(e, 266);
        if (!extended && !udfTag(e, 261))
            return icb;
        icb.fileType = uchar(e[27]);
        const int adType = int(le(e, 34, 2)) & 7;
        icb.size = qint64(le(e, 56, 8));
        icb.modified = udfTime(e, extended ? 92 : 84);
        const qint64 eaLength = qint64(le(e, extended ? 208 : 168, 4));
        const qint64 adLength = qint64(le(e, extended ? 212 : 172, 4));
        const qint64 adAt = (extended ? 216 : 176) + eaLength;
        if (adAt + adLength > e.size())
            return icb;
        if (adType == 3) {
            icb.embedded = true;
            icb.embeddedAt = icb.at + adAt;
        } else if (adType <= 1) {
            parseAds(e.mid(adAt, adLength), adType, partition, icb, 0);
        } else {
            return icb; // extended allocation descriptors: not used by writers in practice
        }
        icb.ok = true;
        return icb;
    }

    // The bytes of a small file or folder.
    QByteArray content(const Icb &icb, qint64 limit) const
    {
        const qint64 size = std::min(icb.size, limit);
        if (icb.embedded)
            return read(icb.embeddedAt, size);
        QByteArray bytes;
        for (const Extent &extent : icb.extents) {
            if (bytes.size() >= size || extent.at < 0)
                break;
            bytes += read(extent.at, std::min<qint64>(extent.length, size - bytes.size()));
        }
        return bytes;
    }

    QString linkTarget(const Icb &icb) const
    {
        const QByteArray bytes = content(icb, 4096);
        QStringList parts;
        bool absolute = false;
        for (qsizetype i = 0; i + 4 <= bytes.size();) {
            const int type = uchar(bytes[i]);
            const int length = uchar(bytes[i + 1]);
            const QByteArray name = bytes.mid(i + 4, length);
            i += 4 + length;
            if (type == 1 || type == 2) {
                absolute = true;
                parts.clear();
            } else if (type == 3) {
                parts << QStringLiteral("..");
            } else if (type == 4) {
                parts << QStringLiteral(".");
            } else if (type == 5) {
                parts << ostaText(name);
            }
        }
        return (absolute ? QStringLiteral("/") : QString()) + parts.join(QLatin1Char('/'));
    }

    void walk(const Icb &folder, const QString &prefix, int depth)
    {
        if (depth > kMaxDepth || m_seen.contains(folder.at) || full())
            return;
        m_seen.insert(folder.at);
        const QByteArray d = content(folder, kMaxDirectory);
        qsizetype i = 0;
        while (i + 38 <= d.size() && !full()) {
            if (!udfTag(d, 257, i))
                break;
            const int characteristics = uchar(d[i + 18]);
            const int nameLength = uchar(d[i + 19]);
            const quint32 block = quint32(le(d, i + 24, 4));
            const int partition = int(le(d, i + 28, 2));
            const qsizetype useLength = qsizetype(le(d, i + 36, 2));
            const QByteArray nameBytes = d.mid(i + 38 + useLength, nameLength);
            i += (38 + useLength + nameLength + 3) & ~qsizetype(3);
            if (characteristics & (0x08 | 0x04)) // the parent, deleted entries
                continue;
            const QString name = pathPart(ostaText(nameBytes));
            if (name.isEmpty())
                continue;
            const Icb icb = readIcb(partition, block);
            const QString path = joined(prefix, name);
            if (!icb.ok) {
                addFile(path, -1, {}, -1, 0, damagedEntryText());
                continue;
            }
            if ((characteristics & 0x02) || icb.fileType == 4) {
                addFolder(path, icb.at, icb.modified);
                walk(icb, path, depth + 1);
                continue;
            }
            if (icb.fileType == 12) {
                addLink(path, icb.at, icb.modified, linkTarget(icb));
                continue;
            }
            if (icb.embedded) {
                addFile(path, icb.at, icb.modified, icb.embeddedAt, icb.size, {});
                continue;
            }
            // One run of bytes: the extents follow each other.
            bool contiguous = !icb.sparse;
            qint64 total = 0;
            for (size_t k = 0; k < icb.extents.size(); ++k) {
                if (k > 0 && icb.extents[k].at != icb.extents[k - 1].at + icb.extents[k - 1].length)
                    contiguous = false;
                total += icb.extents[k].length;
            }
            if (icb.size > 0 && total < icb.size)
                contiguous = false;
            addFile(path, icb.at, icb.modified, icb.extents.empty() ? 0 : icb.extents.front().at, icb.size,
                    contiguous ? QString() : piecesText());
        }
    }

    struct Mapping
    {
        std::vector<Extent> extents; // metadata partition: the metadata file
        std::vector<quint32> table;  // virtual partition: the VAT
        qint64 base = 0;             // virtual: where the physical partition starts
    };
    qint64 m_block = kSector;
    std::vector<qint64> m_partitions; // byte offset of each partition reference; -1: not physical
    std::vector<Mapping> m_mapped;    // a mapped partition reference's blocks
    QSet<qint64> m_seen;
};

} // namespace

bool isDiscImage(QByteArrayView head)
{
    if (head.size() < 16 * kSector + 6)
        return false;
    const QByteArrayView id = head.sliced(16 * kSector + 1, 5);
    return id == QByteArrayView("CD001", 5) || id == QByteArrayView("BEA01", 5);
}

void listDiscImage(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    QByteArray primary;
    QByteArray joliet;
    bool udf = false;
    for (qint64 s = 16; s < 16 + 64; ++s) {
        const QByteArray d = read(s * kSector, kSector);
        if (d.size() < kSector)
            break;
        const QByteArray id = d.mid(1, 5);
        if (id == "CD001") {
            const int type = uchar(d[0]);
            const QByteArray escape = d.mid(88, 3);
            if (type == 1 && primary.isEmpty())
                primary = d;
            else if (type == 2 && joliet.isEmpty() && (escape == "%/@" || escape == "%/C" || escape == "%/E"))
                joliet = d;
        } else if (id == "NSR02" || id == "NSR03") {
            udf = true;
        } else if (id != "BEA01" && id != "TEA01" && id != "BOOT2" && id != "CDW02") {
            break;
        }
    }
    QString why;
    if (udf) {
        ArchiveListing attempt;
        attempt.kind = listing.kind;
        Udf reader(size, read, attempt, cancelled);
        if (reader.list(why)) {
            listing = std::move(attempt);
            return;
        }
    }
    if (primary.isEmpty()) {
        listing.error = why.isEmpty() ? tr("The image's file system is not supported.") : why;
        return;
    }
    // Rock Ridge (Unix names, links) beats Joliet; Joliet beats the short ISO 9660 names.
    Iso9660 reader(size, read, listing, cancelled);
    if (joliet.isEmpty() || Iso9660::hasRockRidge(primary, read))
        reader.list(primary, false);
    else
        reader.list(joliet, true);
    if (!why.isEmpty())
        listing.note = why;
}

} // namespace wplus::archives
