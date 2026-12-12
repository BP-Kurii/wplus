#include "ExecutableMap.h"

#include <QtEndian>

#include <algorithm>
#include <limits>

namespace wplus {

namespace {

// Bounds-checked little/big endian reads from a header block.
class Bytes
{
public:
    Bytes(QByteArray data, bool bigEndian = false) : m_data(std::move(data)), m_big(bigEndian) {}
    bool has(qint64 at, qint64 n) const { return at >= 0 && n >= 0 && at + n <= m_data.size(); }
    quint16 u16(qint64 at) const
    {
        if (!has(at, 2))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + at);
        return m_big ? qFromBigEndian<quint16>(p) : qFromLittleEndian<quint16>(p);
    }
    quint32 u32(qint64 at) const
    {
        if (!has(at, 4))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + at);
        return m_big ? qFromBigEndian<quint32>(p) : qFromLittleEndian<quint32>(p);
    }
    quint64 u64(qint64 at) const
    {
        if (!has(at, 8))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + at);
        return m_big ? qFromBigEndian<quint64>(p) : qFromLittleEndian<quint64>(p);
    }
    QString name(qint64 at, qint64 max) const
    {
        if (at < 0 || at >= m_data.size())
            return {};
        const qint64 n = std::min<qint64>(max, m_data.size() - at);
        const QByteArray bytes = m_data.mid(at, n);
        const qsizetype end = bytes.indexOf('\0');
        return QString::fromLatin1(end < 0 ? bytes : bytes.first(end));
    }
    qint64 size() const { return m_data.size(); }

private:
    QByteArray m_data;
    bool m_big;
};

constexpr qint64 kMaxTable = 4 * 1024 * 1024; // section/load-command tables read at most

QString machineName(quint32 value, quint32 x86, quint32 x64, quint32 arm, quint32 arm64)
{
    if (value == x86)
        return QStringLiteral("x86");
    if (value == x64)
        return QStringLiteral("x64");
    if (value == arm)
        return QStringLiteral("ARM");
    if (value == arm64)
        return QStringLiteral("ARM64");
    return QStringLiteral("machine 0x%1").arg(value, 0, 16);
}

std::optional<ExecutableMap> readPe(const std::function<QByteArray(qint64, qint64)> &read, const Bytes &head)
{
    const qint64 pe = head.u32(0x3C);
    const Bytes header(read(pe, 24 + 240));
    if (header.u32(0) != 0x00004550) // "PE\0\0"
        return std::nullopt;
    const int sections = header.u16(6);
    const int optionalSize = header.u16(20);
    const quint16 magic = header.u16(24);
    if (magic != 0x10B && magic != 0x20B)
        return std::nullopt;
    ExecutableMap map;
    map.kind = ExecutableMap::Kind::Pe;
    map.format = magic == 0x20B ? QStringLiteral("PE32+") : QStringLiteral("PE32");
    map.imageBase = magic == 0x20B ? header.u64(24 + 24) : header.u32(24 + 28);
    const quint16 machine = header.u16(4);
    map.machine = machine == 0x1C4 ? QStringLiteral("ARM") : machineName(machine, 0x14C, 0x8664, 0x1C0, 0xAA64);
    if (const quint32 entry = header.u32(24 + 16))
        map.entryPoint = map.imageBase + entry;
    const quint32 sizeOfHeaders = header.u32(24 + 60);
    if (sizeOfHeaders > 0)
        map.regions.append({QStringLiteral("headers"), map.imageBase, sizeOfHeaders, 0, sizeOfHeaders});
    const qint64 tableAt = pe + 24 + optionalSize;
    const Bytes table(read(tableAt, std::min<qint64>(qint64(sections) * 40, kMaxTable)));
    for (int i = 0; i < sections && table.has(i * 40, 40); ++i) {
        const qint64 at = i * 40;
        const quint32 virtualSize = table.u32(at + 8);
        const quint32 rva = table.u32(at + 12);
        const quint32 rawSize = table.u32(at + 16);
        const quint32 rawAt = table.u32(at + 20);
        ExecutableRegion region;
        region.name = table.name(at, 8);
        region.address = map.imageBase + rva;
        region.size = virtualSize ? virtualSize : rawSize;
        region.fileOffset = rawAt;
        // The loader maps no more than the virtual size from the file.
        region.fileSize = rawAt ? qint64(virtualSize ? std::min(rawSize, virtualSize) : rawSize) : 0;
        region.code = table.u32(at + 36) & 0x20000020; // IMAGE_SCN_CNT_CODE, IMAGE_SCN_MEM_EXECUTE
        map.regions.append(region);
    }
    return map;
}

std::optional<ExecutableMap> readElf(const std::function<QByteArray(qint64, qint64)> &read, const QByteArray &raw)
{
    const bool is64 = raw.size() > 4 && raw[4] == 2;
    const bool big = raw.size() > 5 && raw[5] == 2;
    const Bytes head(raw, big);
    ExecutableMap map;
    map.kind = ExecutableMap::Kind::Elf;
    map.format = is64 ? QStringLiteral("ELF64") : QStringLiteral("ELF32");
    map.machine = machineName(head.u16(0x12), 3, 62, 40, 183);
    if (const quint64 entry = is64 ? head.u64(0x18) : head.u32(0x18))
        map.entryPoint = entry;
    const quint64 phoff = is64 ? head.u64(0x20) : head.u32(0x1C);
    const quint64 shoff = is64 ? head.u64(0x28) : head.u32(0x20);
    const int at = is64 ? 0x36 : 0x2A;
    const int phentsize = head.u16(at), phnum = head.u16(at + 2);
    const int shentsize = head.u16(at + 4), shnum = head.u16(at + 6), shstrndx = head.u16(at + 8);

    // Segments: what the loader maps.
    std::optional<quint64> lowest;
    if (phoff && phentsize >= (is64 ? 56 : 32)) {
        const Bytes table(read(qint64(phoff), std::min<qint64>(qint64(phnum) * phentsize, kMaxTable)), big);
        for (int i = 0; i < phnum && table.has(qint64(i) * phentsize, phentsize); ++i) {
            const qint64 p = qint64(i) * phentsize;
            if (table.u32(p) != 1) // PT_LOAD
                continue;
            ExecutableRegion region;
            region.name = QStringLiteral("LOAD");
            region.fileOffset = qint64(is64 ? table.u64(p + 8) : table.u32(p + 4));
            region.address = is64 ? table.u64(p + 16) : table.u32(p + 8);
            region.fileSize = qint64(is64 ? table.u64(p + 32) : table.u32(p + 16));
            region.size = is64 ? table.u64(p + 40) : table.u32(p + 20);
            region.code = (is64 ? table.u32(p + 4) : table.u32(p + 24)) & 1; // PF_X
            lowest = std::min(lowest.value_or(region.address), region.address);
            map.regions.append(region);
        }
    }
    // Sections: the names (.text, .data), only those loaded.
    if (shoff && shentsize >= (is64 ? 64 : 40)) {
        const Bytes table(read(qint64(shoff), std::min<qint64>(qint64(shnum) * shentsize, kMaxTable)), big);
        const auto field = [&](int i, int off64, int off32, bool wide) -> quint64 {
            const qint64 p = qint64(i) * shentsize;
            return is64 ? (wide ? table.u64(p + off64) : table.u32(p + off64)) : table.u32(p + off32);
        };
        Bytes names(QByteArray(), big);
        if (shstrndx < shnum && table.has(qint64(shstrndx) * shentsize, shentsize))
            names = Bytes(read(qint64(field(shstrndx, 24, 16, true)), std::min<qint64>(qint64(field(shstrndx, 32, 20, true)), kMaxTable)));
        for (int i = 0; i < shnum && table.has(qint64(i) * shentsize, shentsize); ++i) {
            const quint64 flags = field(i, 8, 8, true);
            const quint64 address = field(i, 16, 12, true);
            if (!(flags & 2) || !address) // SHF_ALLOC
                continue;
            ExecutableRegion region;
            region.name = names.name(qint64(field(i, 0, 0, false)), 256);
            if (region.name.isEmpty())
                region.name = QStringLiteral("section %1").arg(i);
            region.address = address;
            region.size = field(i, 32, 20, true);
            region.fileOffset = qint64(field(i, 24, 16, true));
            region.fileSize = field(i, 4, 4, false) == 8 ? 0 : qint64(region.size); // SHT_NOBITS
            region.code = flags & 4; // SHF_EXECINSTR
            map.regions.append(region);
        }
    }
    if (map.regions.isEmpty())
        return std::nullopt;
    map.imageBase = lowest.value_or(0);
    return map;
}

std::optional<ExecutableMap> readMachO(const QByteArray &raw, const std::function<QByteArray(qint64, qint64)> &read)
{
    const quint32 le = qFromLittleEndian<quint32>(raw.constData());
    bool big = false, is64 = false;
    if (le == 0xFEEDFACE || le == 0xFEEDFACF) {
        is64 = le == 0xFEEDFACF;
    } else {
        const quint32 be = qFromBigEndian<quint32>(raw.constData());
        if (be != 0xFEEDFACE && be != 0xFEEDFACF)
            return std::nullopt;
        big = true;
        is64 = be == 0xFEEDFACF;
    }
    const Bytes head(raw, big);
    const quint32 commands = head.u32(16);
    const quint32 commandBytes = head.u32(20);
    const qint64 start = is64 ? 32 : 28;
    const Bytes table(read(start, std::min<qint64>(commandBytes, kMaxTable)), big);
    ExecutableMap map;
    map.kind = ExecutableMap::Kind::MachO;
    map.format = is64 ? QStringLiteral("Mach-O 64-bit") : QStringLiteral("Mach-O");
    map.machine = machineName(head.u32(4), 7, 0x01000007, 12, 0x0100000C);
    std::optional<quint64> entryOffset;
    std::optional<quint64> lowest;
    qint64 at = 0;
    for (quint32 i = 0; i < commands && table.has(at, 8); ++i) {
        const quint32 command = table.u32(at);
        const quint32 size = table.u32(at + 4);
        if (size < 8)
            break;
        if (command == (is64 ? 0x19u : 0x1u)) { // LC_SEGMENT_64 / LC_SEGMENT
            const auto value = [&](qint64 off64, qint64 off32) -> quint64 {
                return is64 ? table.u64(at + off64) : table.u32(at + off32);
            };
            ExecutableRegion segment;
            segment.name = table.name(at + 8, 16);
            segment.address = value(24, 24);
            segment.size = value(32, 28);
            segment.fileOffset = qint64(value(40, 32));
            segment.fileSize = qint64(value(48, 36));
            segment.code = table.u32(at + (is64 ? 60 : 44)) & 4; // VM_PROT_EXECUTE
            if (segment.size > 0 && segment.name != QLatin1String("__PAGEZERO")) {
                lowest = std::min(lowest.value_or(segment.address), segment.address);
                map.regions.append(segment);
            }
            const quint32 sections = table.u32(at + (is64 ? 64 : 48));
            const qint64 sectionSize = is64 ? 80 : 68;
            qint64 s = at + (is64 ? 72 : 56);
            for (quint32 k = 0; k < sections && table.has(s, sectionSize) && s + sectionSize <= at + size; ++k, s += sectionSize) {
                ExecutableRegion section;
                section.name = table.name(s + 16, 16) + QLatin1Char(',') + table.name(s, 16);
                section.address = is64 ? table.u64(s + 32) : table.u32(s + 32);
                section.size = is64 ? table.u64(s + 40) : table.u32(s + 36);
                section.fileOffset = table.u32(s + (is64 ? 48 : 40));
                const quint32 type = table.u32(s + (is64 ? 64 : 56)) & 0xFF;
                const bool zeroFill = type == 1 || type == 0x0C || type == 0x12; // S_ZEROFILL, S_GB_ZEROFILL, S_THREAD_LOCAL_ZEROFILL
                section.fileSize = zeroFill ? 0 : qint64(section.size);
                section.code = table.u32(s + (is64 ? 64 : 56)) & 0x80000400; // S_ATTR_PURE_INSTRUCTIONS, S_ATTR_SOME_INSTRUCTIONS
                if (section.size > 0)
                    map.regions.append(section);
            }
        }
        if (command == 0x80000028 && table.has(at + 8, 8)) // LC_MAIN: the entry as a file offset
            entryOffset = table.u64(at + 8);
        at += size;
    }
    if (map.regions.isEmpty())
        return std::nullopt;
    map.imageBase = lowest.value_or(0);
    if (entryOffset)
        map.entryPoint = map.addressOf(qint64(*entryOffset)).address;
    return map;
}

} // namespace

ExecutableMap::Place ExecutableMap::locate(quint64 address) const
{
    const ExecutableRegion *best = nullptr;
    for (const ExecutableRegion &r : regions)
        if (address >= r.address && address - r.address < r.size && (!best || r.size <= best->size)) // equal: the section, listed after its segment
            best = &r;
    Place place;
    if (!best)
        return place;
    place.region = best->name;
    const quint64 delta = address - best->address;
    if (best->fileSize > 0 && delta < quint64(best->fileSize))
        place.fileOffset = qint64(quint64(best->fileOffset) + delta); // unsigned: see addressOf
    else // the zero-filled tail of a section can still lie in the file through its segment
        for (const ExecutableRegion &r : regions)
            if (r.fileSize > 0 && address >= r.address && address - r.address < quint64(r.fileSize)) {
                place.fileOffset = qint64(quint64(r.fileOffset) + (address - r.address));
                break;
            }
    return place;
}

ExecutableMap::Address ExecutableMap::addressOf(qint64 fileOffset) const
{
    const ExecutableRegion *best = nullptr;
    // In unsigned: while the headers are read, a region may still have a negative offset.
    for (const ExecutableRegion &r : regions)
        if (r.fileSize > 0 && fileOffset >= r.fileOffset && quint64(fileOffset) - quint64(r.fileOffset) < quint64(r.fileSize)
            && (!best || r.fileSize <= best->fileSize))
            best = &r;
    Address result;
    if (best) {
        result.address = best->address + (quint64(fileOffset) - quint64(best->fileOffset));
        result.region = best->name;
    }
    return result;
}

std::optional<ExecutableMap> readExecutableMap(const std::function<QByteArray(qint64, qint64)> &read, qint64 size)
{
    if (size < 64)
        return std::nullopt;
    const QByteArray head = read(0, 64);
    if (head.size() < 64)
        return std::nullopt;
    std::optional<ExecutableMap> map = head.startsWith("MZ")                ? readPe(read, Bytes(head))
                                       : head.startsWith("\x7F" "ELF") ? readElf(read, read(0, 64))
                                                                        : readMachO(head, read);
    if (map) {
        // Offsets and sizes are the header's 64-bit fields: a negative one (or one whose end
        // wraps around) is not in the file, so lookups never compute with it.
        for (ExecutableRegion &r : map->regions) {
            if (r.fileOffset < 0 || r.fileSize < 0 || r.fileOffset > std::numeric_limits<qint64>::max() - r.fileSize) {
                r.fileOffset = 0;
                r.fileSize = 0;
            }
        }
    }
    return map;
}

std::optional<quint64> parseAddress(const QString &text)
{
    QString digits = text.trimmed();
    digits.remove(QLatin1Char('`'));
    digits.remove(QLatin1Char('_'));
    digits.remove(QLatin1Char(' '));
    int base = 16;
    if (digits.startsWith(QLatin1Char('#'))) {
        base = 10;
        digits.remove(0, 1);
    } else if (digits.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        digits.remove(0, 2);
    } else if (digits.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        digits.chop(1);
    }
    if (digits.isEmpty())
        return std::nullopt;
    bool ok = false;
    const quint64 value = digits.toULongLong(&ok, base);
    return ok ? std::optional<quint64>(value) : std::nullopt;
}

} // namespace wplus
