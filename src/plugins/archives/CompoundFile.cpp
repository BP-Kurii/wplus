#include "CompoundFile.h"

#include <QCoreApplication>
#include <QHash>
#include <QStringDecoder>

#include <algorithm>
#include <map>
#include <memory>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

QString damagedDirectory()
{
    return QCoreApplication::translate("wplus::archives", "The archive's directory is damaged.");
}

constexpr quint32 kFree = 0xFFFFFFFF;
constexpr quint32 kEndOfChain = 0xFFFFFFFE;
constexpr quint32 kNoStream = 0xFFFFFFFF;

} // namespace

CompoundFile::CompoundFile(Reader read, qint64 size)
    : m_read(std::move(read))
    , m_size(size)
{
}

std::vector<quint32> CompoundFile::chain(quint32 start, const std::vector<quint32> &table) const
{
    std::vector<quint32> sectors;
    for (quint32 sector = start; sector < table.size() && sectors.size() <= table.size(); sector = table[sector])
        sectors.push_back(sector);
    return sectors;
}

bool CompoundFile::open()
{
    const QByteArray header = m_read(0, 512);
    const QString damaged = damagedDirectory();
    if (header.size() < 512 || !header.startsWith(QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8))) {
        m_error = damaged;
        return false;
    }
    m_shift = int(le(header, 0x1E, 2));
    const int miniShift = int(le(header, 0x20, 2));
    if ((m_shift != 9 && m_shift != 12) || miniShift != 6) {
        m_error = damaged;
        return false;
    }
    const qint64 sectorSize = qint64(1) << m_shift;
    const quint32 perSector = quint32(sectorSize / 4);
    const quint32 fatSectors = quint32(le(header, 0x2C, 4));
    m_miniCutoff = quint32(le(header, 0x38, 4));
    // The FAT's sectors: 109 in the header, the rest in a chain of DIFAT sectors.
    if (qint64(fatSectors) * sectorSize > m_size + sectorSize) {
        m_error = damaged;
        return false;
    }
    std::vector<quint32> fatList;
    for (int i = 0; i < 109 && fatList.size() < fatSectors; ++i)
        fatList.push_back(quint32(le(header, 0x4C + 4 * i, 4)));
    quint32 difat = quint32(le(header, 0x44, 4));
    for (quint32 guard = 0; fatList.size() < fatSectors && difat < kEndOfChain && guard < fatSectors; ++guard) {
        const QByteArray sector = m_read(sectorOffset(difat), sectorSize);
        if (sector.size() < sectorSize) {
            m_error = damaged;
            return false;
        }
        for (quint32 i = 0; i + 1 < perSector && fatList.size() < fatSectors; ++i)
            fatList.push_back(quint32(le(sector, 4 * i, 4)));
        difat = quint32(le(sector, sectorSize - 4, 4));
    }
    m_fat.reserve(size_t(fatSectors) * perSector);
    for (const quint32 sector : fatList) {
        const QByteArray bytes = m_read(sectorOffset(sector), sectorSize);
        if (bytes.size() < sectorSize) {
            m_error = damaged;
            return false;
        }
        for (quint32 i = 0; i < perSector; ++i)
            m_fat.push_back(quint32(le(bytes, 4 * i, 4)));
    }
    // The directory.
    const std::vector<quint32> directory = chain(quint32(le(header, 0x30, 4)), m_fat);
    for (const quint32 sector : directory) {
        const QByteArray bytes = m_read(sectorOffset(sector), sectorSize);
        for (qint64 at = 0; at + 128 <= bytes.size(); at += 128) {
            Entry entry;
            const int nameBytes = std::min(int(le(bytes, at + 0x40, 2)), 64);
            for (int i = 0; i + 2 < nameBytes; i += 2)
                entry.name += QChar(char16_t(le(bytes, at + i, 2)));
            entry.type = uchar(bytes[at + 0x42]);
            entry.left = quint32(le(bytes, at + 0x44, 4));
            entry.right = quint32(le(bytes, at + 0x48, 4));
            entry.child = quint32(le(bytes, at + 0x4C, 4));
            entry.modified = le(bytes, at + 0x6C, 8);
            entry.start = quint32(le(bytes, at + 0x74, 4));
            entry.size = le(bytes, at + 0x78, m_shift == 9 ? 4 : 8);
            m_entries.push_back(entry);
        }
    }
    if (m_entries.empty() || m_entries[0].type != 5) {
        m_error = damaged;
        return false;
    }
    // The mini FAT and the mini stream (in the root entry) for small streams.
    for (const quint32 sector : chain(quint32(le(header, 0x3C, 4)), m_fat)) {
        const QByteArray bytes = m_read(sectorOffset(sector), sectorSize);
        for (quint32 i = 0; i < perSector; ++i)
            m_miniFat.push_back(quint32(le(bytes, 4 * i, 4)));
    }
    m_miniContainer = chain(m_entries[0].start, m_fat);
    return true;
}

std::vector<quint32> CompoundFile::children(quint32 storage) const
{
    std::vector<quint32> result;
    if (storage >= m_entries.size())
        return result;
    // The children form a tree (left, right); in order.
    std::vector<quint32> stack;
    std::vector<bool> seen(m_entries.size());
    quint32 node = m_entries[storage].child;
    while ((node < m_entries.size() && !seen[node]) || !stack.empty()) {
        while (node < m_entries.size() && !seen[node]) {
            seen[node] = true;
            stack.push_back(node);
            node = m_entries[node].left;
        }
        if (stack.empty())
            break;
        node = stack.back();
        stack.pop_back();
        result.push_back(node);
        node = m_entries[node].right;
    }
    return result;
}

QByteArray CompoundFile::stream(const Entry &entry, qint64 limit)
{
    const qint64 size = std::min<qint64>(qint64(entry.size), limit);
    if (size <= 0)
        return {};
    const QByteArray out = streamReader(entry)(0, size);
    if (out.size() < size) {
        m_error = damagedDirectory();
        return {};
    }
    return out;
}

Reader CompoundFile::streamReader(const Entry &entry) const
{
    const bool mini = entry.size < m_miniCutoff && entry.type == 2;
    const auto sectors = std::make_shared<const std::vector<quint32>>(chain(entry.start, mini ? m_miniFat : m_fat));
    const auto container = std::make_shared<const std::vector<quint32>>(m_miniContainer);
    const qint64 sectorSize = mini ? 64 : qint64(1) << m_shift;
    const qint64 size = qint64(entry.size);
    const int shift = m_shift;
    const Reader read = m_read;
    return [=](qint64 offset, qint64 length) {
        QByteArray out;
        length = std::min(length, size - offset);
        while (offset >= 0 && length > 0) {
            const size_t i = size_t(offset / sectorSize);
            if (i >= sectors->size())
                break;
            const qint64 within = offset % sectorSize;
            // Runs of sectors one after another in one read (normal sectors only).
            size_t run = 1;
            if (!mini)
                while (i + run < sectors->size() && (*sectors)[i + run] == (*sectors)[i] + run && qint64(run) * sectorSize - within < length)
                    ++run;
            const qint64 take = std::min<qint64>(length, qint64(run) * sectorSize - within);
            qint64 at = -1;
            if (mini) {
                const qint64 position = qint64((*sectors)[i]) * 64;
                const size_t c = size_t(position >> shift);
                if (c < container->size())
                    at = ((qint64((*container)[c]) + 1) << shift) + (position & ((qint64(1) << shift) - 1)) + within;
            } else {
                at = ((qint64((*sectors)[i]) + 1) << shift) + within;
            }
            const QByteArray bytes = at < 0 ? QByteArray() : read(at, take);
            out += bytes;
            if (bytes.size() < take)
                break;
            offset += take;
            length -= take;
        }
        return out;
    };
}

qint64 CompoundFile::offsetOf(const Entry &entry) const
{
    if (entry.size == 0 || entry.type != 2)
        return -1;
    if (entry.size < m_miniCutoff) {
        const qint64 position = qint64(entry.start) * 64;
        const size_t container = size_t(position >> m_shift);
        return entry.start < m_miniFat.size() && container < m_miniContainer.size()
                   ? sectorOffset(m_miniContainer[container]) + (position & ((qint64(1) << m_shift) - 1))
                   : -1;
    }
    return entry.start < m_fat.size() ? sectorOffset(entry.start) : -1;
}

// ---------------------------------------------------------------- MSI

namespace {

// A stream of the compound file (which starts at the data's offset) as packed data.
PackedData oleData(quint32 index, quint64 size)
{
    QByteArray properties(4, '\0');
    for (int i = 0; i < 4; ++i)
        properties[i] = char(index >> (8 * i));
    return PackedData{0, -1, {{PackedData::Method::OleStream, properties, qint64(size)}}, -1, false, {}, {}};
}

// MSI packs stream names: two characters of [0-9A-Za-z._] in one of 0x3800-0x47FF, one in
// 0x4800-0x483F; 0x4840 starts the name of a table.
QString msiStreamName(const QString &name)
{
    const auto character = [](uint x) -> QChar {
        if (x < 10)
            return QChar(char16_t('0' + x));
        if (x < 36)
            return QChar(char16_t('A' + x - 10));
        if (x < 62)
            return QChar(char16_t('a' + x - 36));
        return QChar(x == 62 ? '.' : '_');
    };
    QString out;
    for (const QChar c : name) {
        const uint u = c.unicode();
        if (u >= 0x3800 && u < 0x4800) {
            out += character((u - 0x3800) & 0x3F);
            out += character(((u - 0x3800) >> 6) & 0x3F);
        } else if (u >= 0x4800 && u < 0x4840) {
            out += character(u - 0x4800);
        } else {
            out += c;
        }
    }
    return out;
}

// Strings of the package: Windows-1252 (or another single-byte code page, read as 1252) or UTF-8.
QString msiText(const QByteArray &bytes, int codePage)
{
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = utf8.decode(bytes);
    if (codePage == 65001 || !utf8.hasError())
        return text;
    static constexpr char16_t k1252[32] = {0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                           0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                           0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};
    text.clear();
    for (const char c : bytes) {
        const uchar u = uchar(c);
        text += u >= 0x80 && u < 0xA0 ? QChar(k1252[u - 0x80]) : QChar(u);
    }
    return text;
}

struct MsiColumn
{
    QString name;
    int size = 2;
    bool string = false;
};

// One table: stored column by column (all rows of the first column, then the second ...).
struct MsiTable
{
    std::vector<MsiColumn> columns;
    std::vector<qint64> starts; // where each column's values begin
    QByteArray data;
    qsizetype rows = 0;
    const std::vector<QString> *strings = nullptr;

    void setUp(std::vector<MsiColumn> cols, QByteArray bytes)
    {
        columns = std::move(cols);
        data = std::move(bytes);
        int rowSize = 0;
        for (const MsiColumn &c : columns)
            rowSize += c.size;
        rows = rowSize > 0 ? data.size() / rowSize : 0;
        qint64 at = 0;
        for (const MsiColumn &c : columns) {
            starts.push_back(at);
            at += qint64(rows) * c.size;
        }
    }
    int column(const QString &name) const
    {
        for (size_t i = 0; i < columns.size(); ++i)
            if (columns[i].name == name)
                return int(i);
        return -1;
    }
    quint32 raw(qsizetype row, int col) const
    {
        const MsiColumn &c = columns[size_t(col)];
        return quint32(le(data, qsizetype(starts[size_t(col)] + qint64(row) * c.size), c.size));
    }
    QString text(qsizetype row, const QString &name) const
    {
        const int col = column(name);
        if (col < 0 || !columns[size_t(col)].string)
            return {};
        const quint32 id = raw(row, col);
        return id < strings->size() ? (*strings)[id] : QString();
    }
    // A number; `none` for an empty cell.
    qint64 number(qsizetype row, const QString &name, qint64 none = -1) const
    {
        const int col = column(name);
        if (col < 0 || columns[size_t(col)].string)
            return none;
        const quint32 value = raw(row, col);
        if (value == 0)
            return none;
        return columns[size_t(col)].size == 4 ? qint64(qint32(value ^ 0x80000000u)) : qint64(qint16(quint16(value ^ 0x8000u)));
    }
};

// The long name of "SHORT~1|Long name" (and the target of "target:source").
QString msiLongName(QString name)
{
    name = name.section(QLatin1Char(':'), 0, 0);
    return name.contains(QLatin1Char('|')) ? name.section(QLatin1Char('|'), 1) : name;
}

bool listMsi(CompoundFile &file, const QHash<QString, quint32> &tables, const QHash<QString, quint32> &streams,
             ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    const auto streamOf = [&](const QString &name) {
        const auto it = tables.constFind(name);
        return it == tables.cend() ? QByteArray() : file.stream(file.entries()[*it], qint64(256) << 20);
    };
    // The strings: lengths and reference counts in _StringPool, the text in _StringData.
    const QByteArray pool = streamOf(QStringLiteral("_StringPool"));
    const QByteArray data = streamOf(QStringLiteral("_StringData"));
    if (pool.size() < 4)
        return false;
    const quint32 head = quint32(le(pool, 0, 4));
    const int refSize = head & 0x80000000u ? 3 : 2;
    const int codePage = int(head & 0xFFFF);
    std::vector<QString> strings{QString()};
    qint64 offset = 0;
    for (qsizetype i = 4; i + 4 <= pool.size();) {
        qint64 length = qint64(le(pool, i, 2));
        const quint32 references = quint32(le(pool, i + 2, 2));
        if (length == 0 && references == 0) { // an unused id
            strings.emplace_back();
            i += 4;
            continue;
        }
        if (length == 0) { // over 64 KB: the length in the next entry
            length = qint64(le(pool, i + 4, 2)) | (qint64(le(pool, i + 6, 2)) << 16);
            i += 8;
        } else {
            i += 4;
        }
        strings.push_back(msiText(data.mid(qsizetype(offset), qsizetype(length)), codePage));
        offset += length;
    }

    // The columns of every table.
    MsiTable columnTable;
    columnTable.strings = &strings;
    columnTable.setUp({{QStringLiteral("Table"), refSize, true}, {QStringLiteral("Number"), 2, false},
                       {QStringLiteral("Name"), refSize, true}, {QStringLiteral("Type"), 2, false}},
                      streamOf(QStringLiteral("_Columns")));
    std::map<QString, std::map<qint64, MsiColumn>> schema;
    for (qsizetype row = 0; row < columnTable.rows; ++row) {
        const int type = int(columnTable.number(row, QStringLiteral("Type"), 0));
        MsiColumn column;
        column.name = columnTable.text(row, QStringLiteral("Name"));
        if ((type & ~0x1000) == 0x0900) { // a stream (binary): an index
            column.size = 2;
        } else if (type & 0x0800) {
            column.size = refSize;
            column.string = true;
        } else {
            column.size = (type & 0xFF) == 4 ? 4 : 2;
        }
        schema[columnTable.text(row, QStringLiteral("Table"))][columnTable.number(row, QStringLiteral("Number"))] = column;
    }
    const auto table = [&](const QString &name) {
        MsiTable t;
        t.strings = &strings;
        std::vector<MsiColumn> columns;
        for (const auto &[number, column] : schema[name])
            columns.push_back(column);
        t.setUp(std::move(columns), streamOf(name));
        return t;
    };
    const MsiTable files = table(QStringLiteral("File"));
    const MsiTable components = table(QStringLiteral("Component"));
    const MsiTable directories = table(QStringLiteral("Directory"));
    const MsiTable media = table(QStringLiteral("Media"));

    // Folders: [TARGETDIR], the standard folders under it as [ProgramFilesFolder] ..., the
    // package's own folders by their long target names ("." adds none).
    QHash<QString, std::pair<QString, QString>> directoryRows; // key: parent, name
    for (qsizetype row = 0; row < directories.rows; ++row)
        directoryRows.insert(directories.text(row, QStringLiteral("Directory")),
                             {directories.text(row, QStringLiteral("Directory_Parent")), directories.text(row, QStringLiteral("DefaultDir"))});
    QHash<QString, QString> resolved;
    const auto folderPath = [&](const QString &key) {
        QStringList parts;
        QString current = key;
        for (int depth = 0; depth < 64; ++depth) {
            if (const auto known = resolved.constFind(current); known != resolved.cend()) {
                parts.prepend(*known);
                break;
            }
            const auto it = directoryRows.constFind(current);
            const QString parent = it == directoryRows.cend() ? QString() : it->first;
            const bool root = parent.isEmpty() || parent == current;
            const bool rootParent = !root && directoryRows.contains(parent)
                                    && (directoryRows[parent].first.isEmpty() || directoryRows[parent].first == parent);
            if (root || (rootParent && current.endsWith(QLatin1String("Folder")))) {
                parts.prepend(QLatin1Char('[') + current + QLatin1Char(']'));
                break;
            }
            const QString name = msiLongName(it->second);
            if (!name.isEmpty() && name != QLatin1String("."))
                parts.prepend(name);
            current = parent;
        }
        const QString path = parts.join(QLatin1Char('/'));
        resolved.insert(key, path);
        return path;
    };
    QHash<QString, QString> componentFolder;
    for (qsizetype row = 0; row < components.rows; ++row)
        componentFolder.insert(components.text(row, QStringLiteral("Component")), components.text(row, QStringLiteral("Directory_")));
    // Where each file is: the media whose last sequence number is the first at or after its own.
    std::vector<std::pair<qint64, QString>> cabinets;
    for (qsizetype row = 0; row < media.rows; ++row)
        cabinets.emplace_back(media.number(row, QStringLiteral("LastSequence")), media.text(row, QStringLiteral("Cabinet")));
    std::sort(cabinets.begin(), cabinets.end());
    // Cabinets inside the package ("#name": a stream): their files by key (the File column).
    QHash<QString, QHash<QString, ArchiveEntry>> inCabinet; // cabinet -> file key -> its entry
    for (const auto &[last, cabinet] : cabinets) {
        if (!cabinet.startsWith(QLatin1Char('#')) || inCabinet.contains(cabinet) || cancelled)
            continue;
        QHash<QString, ArchiveEntry> &keys = inCabinet[cabinet];
        const auto stream = streams.constFind(cabinet.mid(1));
        if (stream == streams.cend())
            continue;
        const CompoundFile::Entry &e = file.entries()[*stream];
        const int container = int(listing.data.size());
        listing.data.push_back(oleData(*stream, e.size));
        const ArchiveListing cab = listArchive(ArchiveKind::Cab, {}, qint64(e.size), file.streamReader(e), cancelled);
        const int first = int(listing.data.size());
        for (PackedData part : cab.data) {
            part.inside = container;
            listing.data.push_back(std::move(part));
        }
        for (ArchiveEntry entry : cab.entries) {
            if (entry.data >= 0)
                entry.data += first;
            entry.offset = -1; // in the stream's sectors, not in one place of the file
            keys.insert(entry.path, entry);
        }
    }

    std::vector<std::pair<qint64, ArchiveEntry>> found;
    for (qsizetype row = 0; row < files.rows; ++row) {
        ArchiveEntry entry;
        const QString folder = folderPath(componentFolder.value(files.text(row, QStringLiteral("Component_"))));
        const QString name = msiLongName(files.text(row, QStringLiteral("FileName")));
        entry.path = folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
        entry.size = files.number(row, QStringLiteral("FileSize"));
        const qint64 sequence = files.number(row, QStringLiteral("Sequence"), 0);
        const qint64 attributes = files.number(row, QStringLiteral("Attributes"), 0);
        const auto cabinet = std::lower_bound(cabinets.begin(), cabinets.end(), std::make_pair(sequence, QString()));
        const bool outside = (attributes & 0x2000) || cabinet == cabinets.end() || cabinet->second.isEmpty();
        entry.method = outside ? tr("Outside the package") : QStringLiteral("CAB");
        if (!outside) {
            const ArchiveEntry *packed = nullptr;
            if (const auto keys = inCabinet.constFind(cabinet->second); keys != inCabinet.cend())
                if (const auto hit = keys->constFind(files.text(row, QStringLiteral("File"))); hit != keys->cend())
                    packed = &*hit;
            if (packed) {
                entry.data = packed->data;
                entry.dataOffset = packed->dataOffset;
                entry.modified = packed->modified;
                entry.method = QStringLiteral("CAB ") + packed->method;
            }
        }
        found.emplace_back(sequence, entry);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (auto &[sequence, entry] : found)
        listing.entries.push_back(std::move(entry));
    return true;
}

// A name for the list: control characters (as in "\5SummaryInformation") as their symbols.
QString visibleName(const QString &name)
{
    QString out = name;
    for (QChar &c : out)
        if (c.unicode() < 0x20)
            c = QChar(char16_t(0x2400 + c.unicode()));
        else if (c == QLatin1Char('/'))
            c = QChar(0x2215);
    return out;
}

} // namespace

void listCompoundFile(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    CompoundFile file(read, size);
    if (!file.open()) {
        listing.error = file.error();
        return;
    }
    // An MSI package: its tables are streams of the root with packed names.
    QHash<QString, quint32> tables, streams;
    for (const quint32 child : file.children(0)) {
        const QString name = msiStreamName(file.entries()[child].name);
        if (name.startsWith(QChar(0x4840)))
            tables.insert(name.mid(1), child);
        else if (file.entries()[child].type == 2)
            streams.insert(name, child);
    }
    if (tables.contains(QStringLiteral("_StringPool")) && tables.contains(QStringLiteral("_Columns"))) {
        listing.kind = ArchiveKind::Msi;
        if (listMsi(file, tables, streams, listing, cancelled) && file.error().isEmpty())
            return;
        listing.entries.clear();
        listing.error = file.error().isEmpty() ? tr("The archive's directory is damaged.") : file.error();
        return;
    }
    // Any other: storages as folders, streams as files.
    std::vector<std::pair<quint32, QString>> pending{{0, QString()}};
    std::vector<bool> seen(file.entries().size());
    while (!pending.empty() && !cancelled) {
        const auto [storage, prefix] = pending.back();
        pending.pop_back();
        for (const quint32 child : file.children(storage)) {
            if (seen[child])
                continue;
            seen[child] = true;
            const CompoundFile::Entry &e = file.entries()[child];
            ArchiveEntry entry;
            entry.path = prefix + visibleName(e.name);
            entry.modified = fileTime(e.modified);
            if (e.type == 1) {
                entry.directory = true;
                pending.emplace_back(child, entry.path + QLatin1Char('/'));
            } else if (e.type == 2) {
                entry.size = qint64(e.size);
                entry.offset = file.offsetOf(e);
                entry.data = int(listing.data.size());
                listing.data.push_back(oleData(child, e.size));
            } else {
                continue;
            }
            listing.entries.push_back(entry);
        }
    }
}

} // namespace wplus::archives
