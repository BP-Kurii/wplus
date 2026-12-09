#include "ProgramSymbols.h"

#include "ExecutableMap.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <QtEndian>

#include <algorithm>

namespace wplus {

namespace {

bool isName(const QString &name)
{
    if (name.isEmpty())
        return false;
    const QChar first = name.front();
    return first.isLetter() || first == QLatin1Char('_') || first == QLatin1Char('.') || first == QLatin1Char('$')
        || first == QLatin1Char('?') || first == QLatin1Char('@');
}

std::optional<quint64> hexNumber(QString text)
{
    text = text.trimmed();
    if (const qsizetype colon = text.lastIndexOf(QLatin1Char(':')); colon >= 0) // Ghidra "ram:00401000"
        text = text.mid(colon + 1);
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        text = text.mid(2);
    if (text.isEmpty() || text.size() > 16)
        return std::nullopt;
    bool ok = false;
    const quint64 value = text.toULongLong(&ok, 16);
    return ok ? std::optional<quint64>(value) : std::nullopt;
}

// "a,"b,c",d" -> a | b,c | d
QStringList csvFields(const QString &line)
{
    QStringList fields;
    QString field;
    bool quoted = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (c == QLatin1Char('"')) {
            if (quoted && i + 1 < line.size() && line[i + 1] == QLatin1Char('"')) {
                field += c;
                ++i;
            } else {
                quoted = !quoted;
            }
        } else if (c == QLatin1Char(',') && !quoted) {
            fields << field.trimmed();
            field.clear();
        } else {
            field += c;
        }
    }
    fields << field.trimmed();
    return fields;
}

// .map: segments "0001:00000000 00001234H .text CODE", then publics "0001:00000400 name [Rva+Base]".
void readMap(const QStringList &lines, const ExecutableMap *map, std::vector<ProgramSymbol> &symbols)
{
    static const QRegularExpression segment(QStringLiteral("^\\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{8,16})\\s+([0-9A-Fa-f]+)H\\s+(\\S+)"));
    static const QRegularExpression publicLine(
        QStringLiteral("^\\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{8,16})\\s+(\\S+)(?:\\s+([0-9A-Fa-f]{8,16})\\b)?"));
    QHash<int, QString> segmentNames;
    bool publics = false;
    for (const QString &line : lines) {
        if (line.contains(QLatin1String("Publics by")) || line.contains(QLatin1String("Static symbols"))) {
            publics = true;
            continue;
        }
        if (!publics) {
            if (const QRegularExpressionMatch m = segment.match(line); m.hasMatch()) {
                QString name = m.captured(4);
                if (const qsizetype dollar = name.indexOf(QLatin1Char('$')); dollar > 0)
                    name.truncate(dollar); // ".text$mn" belongs to ".text"
                segmentNames.insert(m.captured(1).toInt(nullptr, 16), name);
            }
            continue;
        }
        const QRegularExpressionMatch m = publicLine.match(line);
        if (!m.hasMatch() || !isName(m.captured(3)))
            continue;
        const int segmentNumber = m.captured(1).toInt(nullptr, 16);
        const quint64 offset = m.captured(2).toULongLong(nullptr, 16);
        if (const quint64 address = m.captured(4).toULongLong(nullptr, 16); address != 0) {
            symbols.push_back({address, m.captured(3)}); // the linker's "Rva+Base"
            continue;
        }
        if (!map)
            continue;
        // The section by name, else the n-th section of the program.
        const QString wanted = segmentNames.value(segmentNumber);
        const ExecutableRegion *region = nullptr;
        int index = 0;
        for (const ExecutableRegion &r : map->regions) {
            if (r.name == QLatin1String("headers"))
                continue;
            ++index;
            if (!wanted.isEmpty() && r.name == wanted) {
                region = &r;
                break;
            }
            if (wanted.isEmpty() && index == segmentNumber)
                region = &r;
        }
        if (region)
            symbols.push_back({region->address + offset, m.captured(3)});
    }
}

} // namespace

std::optional<SymbolFile> readSymbolFile(const QByteArray &text, const ExecutableMap *map)
{
    const QString all = QString::fromUtf8(text);
    const QStringList lines = all.split(QRegularExpression(QStringLiteral("\\r\\n|\\n|\\r")));
    SymbolFile file;
    static const QRegularExpression lst(QStringLiteral(
        "^\\s*[A-Za-z_.$][\\w.$]*:([0-9A-Fa-f]{6,16})\\s+([A-Za-z_$?@.][\\w$?@.]*)(?=\\s+proc\\b|:|\\s+(?:db|dw|dd|dq|dt|do)\\b)"));
    static const QRegularExpression addressFirst(
        QStringLiteral("^\\s*(?:0x)?([0-9A-Fa-f]{6,16})\\s+(?:[A-Za-z]\\s+)?(\\S+)\\s*$"));
    static const QRegularExpression nameFirst(QStringLiteral("^\\s*(\\S+)\\s+(?:0x)?([0-9A-Fa-f]{6,16})\\s*$"));

    if (all.contains(QLatin1String("Publics by Value")) || all.contains(QLatin1String("Publics by Name"))) {
        file.format = QStringLiteral("map");
        readMap(lines, map, file.symbols);
    } else if (!lines.isEmpty() && lines.front().contains(QLatin1String("Location")) && lines.front().contains(QLatin1Char(','))) {
        // Ghidra: Window > Symbol Table, export as CSV ("Name","Location","Type",...).
        file.format = QStringLiteral("csv");
        const QStringList header = csvFields(lines.front());
        const qsizetype nameColumn = header.indexOf(QStringLiteral("Name"));
        const qsizetype locationColumn = header.indexOf(QStringLiteral("Location"));
        for (qsizetype i = 1; i < lines.size() && nameColumn >= 0 && locationColumn >= 0; ++i) {
            const QStringList fields = csvFields(lines[i]);
            if (fields.size() <= std::max(nameColumn, locationColumn))
                continue;
            if (const auto address = hexNumber(fields[locationColumn]); address && !fields[nameColumn].isEmpty())
                file.symbols.push_back({*address, fields[nameColumn]});
        }
    } else {
        int listing = 0;
        for (const QString &line : lines)
            listing += lst.match(line).hasMatch() ? 1 : 0;
        file.format = listing > 0 ? QStringLiteral("lst") : QStringLiteral("list");
        for (const QString &line : lines) {
            if (listing > 0) {
                if (const QRegularExpressionMatch m = lst.match(line); m.hasMatch())
                    file.symbols.push_back({m.captured(1).toULongLong(nullptr, 16), m.captured(2)});
                continue;
            }
            if (const QRegularExpressionMatch m = addressFirst.match(line); m.hasMatch() && isName(m.captured(2)))
                file.symbols.push_back({m.captured(1).toULongLong(nullptr, 16), m.captured(2)});
            else if (const QRegularExpressionMatch n = nameFirst.match(line); n.hasMatch() && isName(n.captured(1)))
                file.symbols.push_back({n.captured(2).toULongLong(nullptr, 16), n.captured(1)});
        }
    }
    if (file.symbols.empty())
        return std::nullopt;
    std::stable_sort(file.symbols.begin(), file.symbols.end(),
                     [](const ProgramSymbol &a, const ProgramSymbol &b) { return a.address < b.address; });
    file.symbols.erase(std::unique(file.symbols.begin(), file.symbols.end(),
                                   [](const ProgramSymbol &a, const ProgramSymbol &b) { return a.address == b.address; }),
                       file.symbols.end());
    return file;
}

namespace {

constexpr size_t kMaxProgramSymbols = 500000;
constexpr qint64 kMaxTableBytes = 64 * 1024 * 1024;

// Reads a program's bytes by virtual address or file offset, bounds-checked.
class ProgramReader
{
public:
    ProgramReader(const std::function<QByteArray(qint64, qint64)> &read, qint64 size, const ExecutableMap &map, bool big)
        : m_read(read), m_size(size), m_map(map), m_big(big) {}

    QByteArray at(qint64 offset, qint64 length) const
    {
        if (offset < 0 || length <= 0 || offset >= m_size)
            return {};
        return m_read(offset, std::min({length, m_size - offset, kMaxTableBytes}));
    }
    std::optional<qint64> offsetOf(quint64 address) const { return m_map.locate(address).fileOffset; }
    QByteArray atAddress(quint64 address, qint64 length) const
    {
        const auto offset = offsetOf(address);
        return offset ? at(*offset, length) : QByteArray();
    }
    QString string(quint64 address) const { return cString(atAddress(address, 512)); }
    static QString cString(const QByteArray &bytes, qsizetype from = 0)
    {
        if (from < 0 || from >= bytes.size())
            return {};
        const qsizetype end = bytes.indexOf('\0', from);
        return QString::fromLatin1(bytes.mid(from, end < 0 ? -1 : end - from));
    }
    quint64 value(const QByteArray &bytes, qsizetype at, int width) const
    {
        if (at < 0 || at + width > bytes.size())
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(bytes.constData() + at);
        switch (width) {
        case 2: return m_big ? qFromBigEndian<quint16>(p) : qFromLittleEndian<quint16>(p);
        case 4: return m_big ? qFromBigEndian<quint32>(p) : qFromLittleEndian<quint32>(p);
        case 8: return m_big ? qFromBigEndian<quint64>(p) : qFromLittleEndian<quint64>(p);
        }
        return uchar(bytes[at]);
    }

private:
    const std::function<QByteArray(qint64, qint64)> &m_read;
    qint64 m_size;
    const ExecutableMap &m_map;
    bool m_big;
};

void peSymbols(const ProgramReader &r, const ExecutableMap &map, std::vector<ProgramSymbol> &out)
{
    const QByteArray dos = r.at(0, 64);
    const qint64 pe = qint64(r.value(dos, 0x3C, 4));
    const QByteArray header = r.at(pe, 24 + 240);
    const bool plus = r.value(header, 24, 2) == 0x20B;
    const qsizetype directories = 24 + (plus ? 112 : 96);
    const auto directory = [&](int i) {
        return std::pair<quint64, quint64>(r.value(header, directories + i * 8, 4), r.value(header, directories + i * 8 + 4, 4));
    };
    const quint64 base = map.imageBase;

    // Exports.
    if (const auto [rva, size] = directory(0); rva && size) {
        const QByteArray dir = r.atAddress(base + rva, 40);
        const quint64 functions = r.value(dir, 28, 4), names = r.value(dir, 32, 4), ordinals = r.value(dir, 36, 4);
        const quint64 nameCount = std::min<quint64>(r.value(dir, 24, 4), kMaxProgramSymbols);
        const quint64 functionCount = std::min<quint64>(r.value(dir, 20, 4), kMaxProgramSymbols);
        const QByteArray nameTable = r.atAddress(base + names, qint64(nameCount * 4));
        const QByteArray ordinalTable = r.atAddress(base + ordinals, qint64(nameCount * 2));
        const QByteArray functionTable = r.atAddress(base + functions, qint64(functionCount * 4));
        for (quint64 i = 0; i < nameCount; ++i) {
            const quint64 ordinal = r.value(ordinalTable, qsizetype(i * 2), 2);
            const quint64 target = r.value(functionTable, qsizetype(ordinal * 4), 4);
            if (!target || (target >= rva && target < rva + size)) // forwarded
                continue;
            const QString name = r.string(base + r.value(nameTable, qsizetype(i * 4), 4));
            if (!name.isEmpty())
                out.push_back({base + target, name});
        }
    }

    // Imports: one name per slot of the import address table.
    if (const auto [rva, size] = directory(1); rva && size) {
        const int slot = plus ? 8 : 4;
        for (quint64 d = 0; d < 4096 && out.size() < kMaxProgramSymbols; ++d) {
            const QByteArray descriptor = r.atAddress(base + rva + d * 20, 20);
            const quint64 lookup = r.value(descriptor, 0, 4), dllName = r.value(descriptor, 12, 4), first = r.value(descriptor, 16, 4);
            if (descriptor.size() < 20 || (!lookup && !first))
                break;
            const QString dll = r.string(base + dllName);
            const quint64 thunks = lookup ? lookup : first;
            const QByteArray table = r.atAddress(base + thunks, 65536 * slot);
            for (qsizetype i = 0; i + slot <= table.size() && out.size() < kMaxProgramSymbols; i += slot) {
                const quint64 entry = r.value(table, i, slot);
                if (!entry)
                    break;
                const bool byOrdinal = entry >> (slot * 8 - 1);
                const QString name = byOrdinal ? QStringLiteral("#%1").arg(entry & 0xFFFF)
                                               : r.string(base + (entry & 0x7FFFFFFF) + 2);
                out.push_back({base + first + quint64(i), dll + QLatin1Char('!') + name});
            }
        }
    }
}

void elfSymbols(const ProgramReader &r, std::vector<ProgramSymbol> &out)
{
    const QByteArray head = r.at(0, 64);
    const bool is64 = head.size() > 4 && head[4] == 2;
    const qint64 shoff = qint64(is64 ? r.value(head, 0x28, 8) : r.value(head, 0x20, 4));
    const int at = is64 ? 0x3A : 0x2E;
    const int shentsize = int(r.value(head, at, 2)), shnum = int(r.value(head, at + 2, 2));
    if (!shoff || shentsize < (is64 ? 64 : 40) || shnum <= 0)
        return;
    const QByteArray table = r.at(shoff, qint64(shnum) * shentsize);
    struct Section { quint32 type; quint64 offset, size; quint32 link; quint64 entsize; };
    std::vector<Section> sections;
    for (int i = 0; i < shnum && qsizetype(i + 1) * shentsize <= table.size(); ++i) {
        const qsizetype p = qsizetype(i) * shentsize;
        if (is64)
            sections.push_back({quint32(r.value(table, p + 4, 4)), r.value(table, p + 24, 8), r.value(table, p + 32, 8),
                                quint32(r.value(table, p + 40, 4)), r.value(table, p + 56, 8)});
        else
            sections.push_back({quint32(r.value(table, p + 4, 4)), r.value(table, p + 16, 4), r.value(table, p + 20, 4),
                                quint32(r.value(table, p + 24, 4)), r.value(table, p + 36, 4)});
    }
    const int symbolSize = is64 ? 24 : 16;
    QHash<quint32, std::pair<QByteArray, QByteArray>> symbolTables; // section -> (symbols, strings)
    const auto symbolsOf = [&](quint32 index) -> const std::pair<QByteArray, QByteArray> & {
        auto it = symbolTables.find(index);
        if (it == symbolTables.end()) {
            std::pair<QByteArray, QByteArray> data;
            if (index < sections.size() && sections[index].link < sections.size()) {
                data.first = r.at(qint64(sections[index].offset), qint64(sections[index].size));
                const Section &strings = sections[sections[index].link];
                data.second = r.at(qint64(strings.offset), qint64(strings.size));
            }
            it = symbolTables.insert(index, data);
        }
        return *it;
    };
    const auto symbol = [&](const std::pair<QByteArray, QByteArray> &data, quint64 i, quint64 &value, int &type, int &section) {
        const qsizetype p = qsizetype(i) * symbolSize;
        if (p + symbolSize > data.first.size())
            return QString();
        const quint64 name = r.value(data.first, p, 4);
        if (is64) {
            type = uchar(data.first[p + 4]) & 0xF;
            section = int(r.value(data.first, p + 6, 2));
            value = r.value(data.first, p + 8, 8);
        } else {
            value = r.value(data.first, p + 4, 4);
            type = uchar(data.first[p + 12]) & 0xF;
            section = int(r.value(data.first, p + 14, 2));
        }
        return ProgramReader::cString(data.second, qsizetype(name));
    };
    for (quint32 s = 0; s < sections.size(); ++s) {
        const Section &section = sections[s];
        if (section.type == 2 || section.type == 11) { // SHT_SYMTAB, SHT_DYNSYM
            const auto &data = symbolsOf(s);
            const quint64 count = std::min<quint64>(quint64(data.first.size()) / quint64(symbolSize), kMaxProgramSymbols);
            for (quint64 i = 1; i < count && out.size() < kMaxProgramSymbols; ++i) {
                quint64 value = 0;
                int type = 0, index = 0;
                const QString name = symbol(data, i, value, type, index);
                if (!name.isEmpty() && value && index != 0 && (type == 1 || type == 2)) // OBJECT, FUNC
                    out.push_back({value, name});
            }
        } else if ((section.type == 4 || section.type == 9) && section.link < sections.size()
                   && sections[section.link].type == 11) { // SHT_RELA / SHT_REL against .dynsym
            const int entry = section.type == 4 ? (is64 ? 24 : 12) : (is64 ? 16 : 8);
            const QByteArray relocations = r.at(qint64(section.offset), qint64(section.size));
            const auto &data = symbolsOf(section.link);
            for (qsizetype p = 0; p + entry <= relocations.size() && out.size() < kMaxProgramSymbols; p += entry) {
                const quint64 offset = r.value(relocations, p, is64 ? 8 : 4);
                const quint64 info = r.value(relocations, p + (is64 ? 8 : 4), is64 ? 8 : 4);
                const quint64 index = is64 ? info >> 32 : info >> 8;
                quint64 value = 0;
                int type = 0, sectionIndex = 0;
                const QString name = index ? symbol(data, index, value, type, sectionIndex) : QString();
                if (!name.isEmpty() && offset)
                    out.push_back({offset, name + QLatin1String("@got")});
            }
        }
    }
}

} // namespace

std::vector<ProgramSymbol> readProgramSymbols(const std::function<QByteArray(qint64, qint64)> &read, qint64 size,
                                              const ExecutableMap &map)
{
    std::vector<ProgramSymbol> symbols;
    if (map.kind == ExecutableMap::Kind::Pe) {
        peSymbols(ProgramReader(read, size, map, false), map, symbols);
    } else if (map.kind == ExecutableMap::Kind::Elf) {
        const QByteArray head = read(0, 6);
        elfSymbols(ProgramReader(read, size, map, head.size() > 5 && head[5] == 2), symbols);
    }
    if (map.entryPoint)
        symbols.insert(symbols.begin(), {*map.entryPoint, QStringLiteral("entry")}); // a real name wins below
    std::stable_sort(symbols.begin(), symbols.end(), [](const ProgramSymbol &a, const ProgramSymbol &b) {
        return a.address < b.address;
    });
    // One name per address: the first that is not "entry", then "entry".
    std::vector<ProgramSymbol> unique;
    unique.reserve(symbols.size());
    for (ProgramSymbol &s : symbols) {
        if (!unique.empty() && unique.back().address == s.address) {
            if (unique.back().name == QLatin1String("entry") && s.name != QLatin1String("entry"))
                unique.back().name = std::move(s.name);
            continue;
        }
        unique.push_back(std::move(s));
    }
    return unique;
}

} // namespace wplus
