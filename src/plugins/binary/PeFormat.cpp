#include "BinaryFormats.h"
#include "RegionBuilder.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QTimeZone>

namespace wplus::binary {

namespace {

QString machineName(quint64 machine)
{
    switch (machine) {
    case 0x014C: return QStringLiteral("x86 (i386)");
    case 0x8664: return QStringLiteral("x64 (AMD64)");
    case 0xAA64: return QStringLiteral("ARM64");
    case 0x01C0: return QStringLiteral("ARM");
    case 0x01C4: return QStringLiteral("ARMv7 Thumb");
    case 0x0200: return QStringLiteral("IA-64");
    default: return {};
    }
}

QString subsystemName(quint64 subsystem)
{
    switch (subsystem) {
    case 1: return QStringLiteral("native");
    case 2: return QStringLiteral("Windows GUI");
    case 3: return QStringLiteral("Windows console");
    case 9: return QStringLiteral("Windows CE");
    case 10: return QStringLiteral("EFI application");
    case 14: return QStringLiteral("Xbox");
    default: return {};
    }
}

QStringList characteristicNames(quint64 flags)
{
    static const std::pair<quint64, const char *> names[] = {
        {0x0002, "executable"}, {0x0020, "large address aware"}, {0x0100, "32 bit"}, {0x0200, "debug stripped"},
        {0x1000, "system"}, {0x2000, "DLL"}};
    QStringList list;
    for (const auto &[flag, name] : names) {
        if (flags & flag)
            list << QString::fromLatin1(name);
    }
    return list;
}

BinaryCategory sectionCategory(const QString &name)
{
    if (name == QLatin1String(".rsrc"))
        return BinaryCategory::Metadata;
    if (name == QLatin1String(".reloc") || name == QLatin1String(".pdata") || name == QLatin1String(".idata")
        || name == QLatin1String(".edata"))
        return BinaryCategory::Index;
    if (name == QLatin1String(".rdata") || name == QLatin1String(".data") || name == QLatin1String(".text")
        || name == QLatin1String(".bss") || name == QLatin1String(".tls"))
        return BinaryCategory::Data;
    return BinaryCategory::Other;
}

} // namespace

int PeFormat::detect(const QString &fileName, QByteArrayView head) const
{
    if (!head.startsWith("MZ"))
        return 0;
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    static const QStringList suffixes{QStringLiteral("exe"), QStringLiteral("dll"), QStringLiteral("sys"),
                                      QStringLiteral("ocx"), QStringLiteral("efi"), QStringLiteral("scr"), QStringLiteral("cpl")};
    return suffixes.contains(suffix) ? 100 : 80;
}

BinaryStructure PeFormat::analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                  const std::atomic_bool &cancelled) const
{
    RegionBuilder b(size, read, cancelled);
    quint64 clrRva = 0;
    quint64 clrSize = 0;
    quint64 resourceRva = 0;
    quint64 resourceSize = 0;
    if (size < 64 || b.bytes(0, 2) != "MZ")
        return b.finish();
    const bool le = false; // PE is little endian
    const int dos = b.section(QStringLiteral("DOS header"), BinaryCategory::Header, 0, 64);
    b.textField(QStringLiteral("e_magic"), 0, 2, dos);
    static const char *dosFields[] = {"e_cblp", "e_cp", "e_crlc", "e_cparhdr", "e_minalloc", "e_maxalloc", "e_ss",
                                      "e_sp",   "e_csum", "e_ip", "e_cs",      "e_lfarlc",   "e_ovno"};
    for (int i = 0; i < 13; ++i)
        b.numberField(QString::fromLatin1(dosFields[i]), 2 + i * 2, 2, le, dos);
    b.bytesField(QStringLiteral("e_res"), 28, 8, dos);
    b.numberField(QStringLiteral("e_oemid"), 36, 2, le, dos);
    b.numberField(QStringLiteral("e_oeminfo"), 38, 2, le, dos);
    b.bytesField(QStringLiteral("e_res2"), 40, 20, dos);
    const qint64 pe = qint64(b.numberField(QStringLiteral("e_lfanew (PE header offset)"), 60, 4, le, dos));
    if (pe > 64 && pe <= size)
        b.section(QStringLiteral("DOS stub"), BinaryCategory::Other, 64, pe);
    if (pe < 64 || pe + 24 > size || b.bytes(pe, 4) != QByteArray("PE\0\0", 4))
        return b.finish();

    const int signature = b.section(QStringLiteral("PE signature"), BinaryCategory::Signature, pe, pe + 4);
    b.textField(QStringLiteral("Signature"), pe, 4, signature);

    const qint64 coff = pe + 4;
    const int coffSection = b.section(QStringLiteral("COFF header"), BinaryCategory::Header, coff, coff + 20);
    b.numberField(QStringLiteral("Machine"), coff, 2, le, coffSection, false, machineName(b.number(coff, 2, le)));
    const int sections = int(b.numberField(QStringLiteral("NumberOfSections"), coff + 2, 2, le, coffSection));
    {
        const quint64 stamp = b.number(coff + 4, 4, le);
        b.field(QStringLiteral("TimeDateStamp"), QStringLiteral("UInt32 LE"),
                QDateTime::fromSecsSinceEpoch(qint64(stamp), QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                    + QStringLiteral(" UTC"),
                coff + 4, 4, coffSection);
    }
    b.numberField(QStringLiteral("PointerToSymbolTable"), coff + 8, 4, le, coffSection);
    b.numberField(QStringLiteral("NumberOfSymbols"), coff + 12, 4, le, coffSection);
    const qint64 optionalSize = qint64(b.numberField(QStringLiteral("SizeOfOptionalHeader"), coff + 16, 2, le, coffSection));
    b.numberField(QStringLiteral("Characteristics"), coff + 18, 2, le, coffSection, false,
                  characteristicNames(b.number(coff + 18, 2, le)).join(QStringLiteral(", ")));

    const qint64 opt = coff + 20;
    if (optionalSize >= 24 && opt + optionalSize <= size) {
        const int optional = b.section(QStringLiteral("Optional header"), BinaryCategory::Header, opt, opt + optionalSize);
        const quint64 magic = b.number(opt, 2, le);
        const bool plus = magic == 0x20B;
        b.numberField(QStringLiteral("Magic"), opt, 2, le, optional, false,
                      plus ? QStringLiteral("PE32+ (64 bit)") : magic == 0x10B ? QStringLiteral("PE32 (32 bit)") : QString());
        b.numberField(QStringLiteral("MajorLinkerVersion"), opt + 2, 1, le, optional);
        b.numberField(QStringLiteral("MinorLinkerVersion"), opt + 3, 1, le, optional);
        b.numberField(QStringLiteral("SizeOfCode"), opt + 4, 4, le, optional);
        b.numberField(QStringLiteral("SizeOfInitializedData"), opt + 8, 4, le, optional);
        b.numberField(QStringLiteral("SizeOfUninitializedData"), opt + 12, 4, le, optional);
        b.numberField(QStringLiteral("AddressOfEntryPoint"), opt + 16, 4, le, optional);
        b.numberField(QStringLiteral("BaseOfCode"), opt + 20, 4, le, optional);
        qint64 at = opt + 24;
        if (!plus) {
            b.numberField(QStringLiteral("BaseOfData"), at, 4, le, optional);
            at += 4;
        }
        const int word = plus ? 8 : 4;
        b.numberField(QStringLiteral("ImageBase"), at, word, le, optional);
        at += word;
        const std::pair<const char *, int> fields[] = {
            {"SectionAlignment", 4}, {"FileAlignment", 4}, {"MajorOperatingSystemVersion", 2},
            {"MinorOperatingSystemVersion", 2}, {"MajorImageVersion", 2}, {"MinorImageVersion", 2},
            {"MajorSubsystemVersion", 2}, {"MinorSubsystemVersion", 2}, {"Win32VersionValue", 4}, {"SizeOfImage", 4},
            {"SizeOfHeaders", 4}, {"CheckSum", 4}};
        for (const auto &[name, bytes] : fields) {
            b.numberField(QString::fromLatin1(name), at, bytes, le, optional);
            at += bytes;
        }
        b.numberField(QStringLiteral("Subsystem"), at, 2, le, optional, false, subsystemName(b.number(at, 2, le)));
        b.numberField(QStringLiteral("DllCharacteristics"), at + 2, 2, le, optional);
        at += 4;
        for (const char *name : {"SizeOfStackReserve", "SizeOfStackCommit", "SizeOfHeapReserve", "SizeOfHeapCommit"}) {
            b.numberField(QString::fromLatin1(name), at, word, le, optional);
            at += word;
        }
        b.numberField(QStringLiteral("LoaderFlags"), at, 4, le, optional);
        const int directories = int(std::min<quint64>(16, b.numberField(QStringLiteral("NumberOfRvaAndSizes"), at + 4, 4, le, optional)));
        at += 8;
        static const char *directoryNames[] = {"Export table", "Import table", "Resource table", "Exception table",
                                               "Certificate table", "Base relocation table", "Debug", "Architecture",
                                               "Global pointer", "TLS table", "Load config table", "Bound import",
                                               "Import address table", "Delay import descriptor", "CLR runtime header",
                                               "Reserved"};
        if (directories > 2) { // the resources (icons, version, manifest ...)
            resourceRva = b.number(at + 2 * 8, 4, le);
            resourceSize = b.number(at + 2 * 8 + 4, 4, le);
        }
        if (directories > 14) { // the CLR runtime header: a .NET assembly
            clrRva = b.number(at + 14 * 8, 4, le);
            clrSize = b.number(at + 14 * 8 + 4, 4, le);
        }
        if (directories > 0 && at + directories * 8 <= opt + optionalSize) {
            const int table = b.section(QStringLiteral("Data directories"), BinaryCategory::Index, at, at + directories * 8, optional);
            for (int d = 0; d < directories; ++d) {
                const qint64 entry = at + d * 8;
                b.field(QString::fromLatin1(directoryNames[d]), QStringLiteral("UInt32 LE[2]"),
                        QStringLiteral("RVA 0x%1, %2 bytes")
                            .arg(QString::number(b.number(entry, 4, le), 16).toUpper())
                            .arg(b.number(entry + 4, 4, le)),
                        entry, 8, table);
            }
        }
    }

    // The section table and the sections' data (and where virtual addresses are in the file).
    struct Mapped
    {
        quint64 virtualAddress;
        quint64 virtualSize;
        qint64 rawPointer;
        qint64 rawSize;
        int region;
    };
    std::vector<Mapped> mapped;
    const qint64 table = opt + optionalSize;
    const int count = std::min(sections, 96);
    if (count > 0 && table + count * 40 <= size) {
        const int tableSection = b.section(QStringLiteral("Section table"), BinaryCategory::Index, table, table + count * 40);
        qint64 dataEnd = table + count * 40;
        for (int i = 0; i < count && !b.stop(); ++i) {
            const qint64 header = table + i * 40;
            QByteArray rawName = b.bytes(header, 8);
            if (const qsizetype nul = rawName.indexOf('\0'); nul >= 0)
                rawName.truncate(nul);
            const QString name = QString::fromLatin1(rawName);
            const int entry = b.section(name + QStringLiteral(" header"), BinaryCategory::Index, header, header + 40, tableSection);
            b.textField(QStringLiteral("Name"), header, 8, entry);
            const quint64 virtualSize = b.numberField(QStringLiteral("VirtualSize"), header + 8, 4, le, entry);
            const quint64 virtualAddress = b.numberField(QStringLiteral("VirtualAddress"), header + 12, 4, le, entry);
            const qint64 rawSize = qint64(b.numberField(QStringLiteral("SizeOfRawData"), header + 16, 4, le, entry));
            const qint64 rawPointer = qint64(b.numberField(QStringLiteral("PointerToRawData"), header + 20, 4, le, entry));
            b.numberField(QStringLiteral("PointerToRelocations"), header + 24, 4, le, entry);
            b.numberField(QStringLiteral("PointerToLinenumbers"), header + 28, 4, le, entry);
            b.numberField(QStringLiteral("NumberOfRelocations"), header + 32, 2, le, entry);
            b.numberField(QStringLiteral("NumberOfLinenumbers"), header + 34, 2, le, entry);
            b.numberField(QStringLiteral("Characteristics"), header + 36, 4, le, entry);
            if (rawSize > 0 && rawPointer > 0 && rawPointer < size) {
                const int region = b.section(name.isEmpty() ? QStringLiteral("(section %1)").arg(i + 1) : name, sectionCategory(name),
                                             rawPointer, std::min(size, rawPointer + rawSize));
                mapped.push_back({virtualAddress, std::max<quint64>(virtualSize, quint64(rawSize)), rawPointer, rawSize, region});
                dataEnd = std::max(dataEnd, std::min(size, rawPointer + rawSize));
            }
        }
        if (dataEnd < size) // e.g. a signature or an installer's payload
            b.section(QStringLiteral("Overlay"), BinaryCategory::Other, dataEnd, size);
    }

    // .NET: the CLR header, the metadata root and its streams (#~ tables, #Strings, #US, #GUID, #Blob).
    const auto toFile = [&](quint64 rva, int *region) -> qint64 {
        for (const Mapped &m : mapped) {
            if (rva >= m.virtualAddress && rva < m.virtualAddress + m.virtualSize && qint64(rva - m.virtualAddress) < m.rawSize) {
                if (region)
                    *region = m.region;
                return m.rawPointer + qint64(rva - m.virtualAddress);
            }
        }
        return -1;
    };
    // Resources: a tree of type, name and language, with the data elsewhere in the file.
    int resourceParent = -1;
    const qint64 resources = resourceRva && resourceSize >= 16 ? toFile(resourceRva, &resourceParent) : -1;
    if (resources >= 0 && !b.stop()) {
        static const QHash<quint64, QString> typeNames{
            {1, QStringLiteral("cursor")}, {2, QStringLiteral("bitmap")}, {3, QStringLiteral("icon")}, {4, QStringLiteral("menu")},
            {5, QStringLiteral("dialog")}, {6, QStringLiteral("string table")}, {7, QStringLiteral("font directory")}, {8, QStringLiteral("font")},
            {9, QStringLiteral("accelerators")}, {10, QStringLiteral("raw data")}, {11, QStringLiteral("message table")},
            {12, QStringLiteral("cursor group")}, {14, QStringLiteral("icon group")}, {16, QStringLiteral("version")},
            {17, QStringLiteral("dialog include")}, {19, QStringLiteral("plug and play")}, {20, QStringLiteral("VxD")},
            {21, QStringLiteral("animated cursor")}, {22, QStringLiteral("animated icon")}, {23, QStringLiteral("HTML")},
            {24, QStringLiteral("manifest")}};
        const qint64 resourcesEnd = std::min<qint64>(size, resources + qint64(resourceSize));
        const int tree = b.section(QStringLiteral("Resources"), BinaryCategory::Metadata, resources, resourcesEnd, resourceParent);
        // The name of an entry: an id, or a UTF-16 string (high bit) in the resource section.
        const auto entryName = [&](quint64 nameField, int level) -> QString {
            if (nameField & 0x80000000u) {
                const qint64 at = resources + qint64(nameField & 0x7FFFFFFF);
                const int length = int(std::min<quint64>(b.number(at, 2, false), 256));
                const QByteArray bytes = b.bytes(at + 2, length * 2);
                QString name;
                for (qsizetype i = 0; i + 1 < bytes.size(); i += 2)
                    name += QChar(char16_t(quint8(bytes[i]) | (quint8(bytes[i + 1]) << 8)));
                return name;
            }
            if (level == 0 && typeNames.contains(nameField))
                return typeNames.value(nameField);
            return level == 2 ? QStringLiteral("language %1").arg(nameField) : QString::number(nameField);
        };
        int visited = 0;
        std::function<void(qint64, int, const QStringList &)> directory = [&](qint64 offset, int level, const QStringList &path) {
            const qint64 at = resources + offset;
            if (level > 3 || at + 16 > resourcesEnd || ++visited > 4000 || b.stop())
                return;
            const int count = int(std::min<quint64>(b.number(at + 12, 2, false) + b.number(at + 14, 2, false), 2000));
            const int table = b.section(path.isEmpty() ? QStringLiteral("Resource directory")
                                                       : QStringLiteral("Resource directory: %1").arg(path.join(QStringLiteral(" › "))),
                                        BinaryCategory::Index, at, std::min(resourcesEnd, at + 16 + count * 8), tree);
            b.numberField(QStringLiteral("NamedEntries"), at + 12, 2, false, table);
            b.numberField(QStringLiteral("IdEntries"), at + 14, 2, false, table);
            for (int i = 0; i < count && !b.stop(); ++i) {
                const qint64 entry = at + 16 + i * 8;
                const quint64 nameField = b.number(entry, 4, false);
                const quint64 target = b.number(entry + 4, 4, false);
                const QString name = entryName(nameField, level);
                b.field(name, QStringLiteral("Resource entry"),
                        target & 0x80000000u ? QStringLiteral("directory at 0x%1").arg(QString::number(target & 0x7FFFFFFF, 16).toUpper())
                                             : QStringLiteral("data at 0x%1").arg(QString::number(target, 16).toUpper()),
                        entry, 8, table);
                const QStringList here = path + QStringList{name};
                if (target & 0x80000000u) {
                    directory(qint64(target & 0x7FFFFFFF), level + 1, here);
                    continue;
                }
                // A data entry: where the data is (an RVA) and how long.
                const qint64 dataEntry = resources + qint64(target);
                if (dataEntry + 16 > resourcesEnd)
                    continue;
                const int entrySection = b.section(QStringLiteral("Resource data entry: %1").arg(here.join(QStringLiteral(" › "))),
                                                   BinaryCategory::Index, dataEntry, dataEntry + 16, tree);
                const quint64 dataRva = b.numberField(QStringLiteral("DataRVA"), dataEntry, 4, false, entrySection);
                const quint64 dataSize = b.numberField(QStringLiteral("Size"), dataEntry + 4, 4, false, entrySection);
                b.numberField(QStringLiteral("CodePage"), dataEntry + 8, 4, false, entrySection);
                const qint64 data = toFile(dataRva, nullptr);
                if (data < 0 || dataSize == 0)
                    continue;
                const qint64 dataEnd = std::min<qint64>(size, data + qint64(dataSize));
                const QString type = path.value(0, name);
                const int blob = b.section(QStringLiteral("%1").arg(here.join(QStringLiteral(" › "))),
                                           type == QLatin1String("manifest") ? BinaryCategory::Text : BinaryCategory::Data, data, dataEnd, tree);
                if (type == QLatin1String("manifest")) {
                    b.textField(QStringLiteral("XML"), data, std::min<qint64>(dataEnd - data, 4096), blob);
                } else if (type == QLatin1String("version")) {
                    // VS_VERSIONINFO: the fixed file info, then "Key = Value" strings (UTF-16).
                    const QByteArray info = b.bytes(data, std::min<qint64>(dataEnd - data, 65536));
                    const auto word = [&](qsizetype k) { return k + 1 < info.size() ? int(quint8(info[k]) | (quint8(info[k + 1]) << 8)) : 0; };
                    const auto text = [&](qsizetype k, qsizetype *end) {
                        QString t;
                        for (; k + 1 < info.size(); k += 2) {
                            const char16_t c = char16_t(word(k));
                            if (c == 0) {
                                k += 2;
                                break;
                            }
                            t += QChar(c);
                        }
                        *end = k;
                        return t;
                    };
                    const qsizetype fixed = info.indexOf(QByteArray::fromHex("BD04EFFE"));
                    if (fixed >= 0 && fixed + 52 <= info.size()) {
                        const auto version = [&](qsizetype k) {
                            return QStringLiteral("%1.%2.%3.%4").arg(word(k + 2)).arg(word(k)).arg(word(k + 6)).arg(word(k + 4));
                        };
                        b.field(QStringLiteral("FileVersion (fixed)"), QStringLiteral("UInt16[4]"), version(fixed + 8), data + fixed + 8, 8, blob);
                        b.field(QStringLiteral("ProductVersion (fixed)"), QStringLiteral("UInt16[4]"), version(fixed + 16), data + fixed + 16, 8, blob);
                    }
                    // String entries: wLength, wValueLength, wType = 1, key, padding, value.
                    for (const char *key : {"CompanyName", "FileDescription", "FileVersion", "InternalName", "LegalCopyright", "OriginalFilename",
                                            "ProductName", "ProductVersion", "Comments"}) {
                        QByteArray pattern;
                        for (const char *c = key; *c; ++c)
                            pattern += QByteArray(1, *c) + QByteArray(1, '\0');
                        pattern += QByteArray(2, '\0');
                        const qsizetype k = info.indexOf(pattern);
                        if (k < 6)
                            continue;
                        const qsizetype valueStart = (k + pattern.size() + 3) / 4 * 4;
                        qsizetype valueEnd = valueStart;
                        const QString value = text(valueStart, &valueEnd);
                        b.field(QString::fromLatin1(key), QStringLiteral("UTF-16"), value, data + valueStart, valueEnd - valueStart, blob);
                    }
                }
            }
        };
        directory(0, 0, {});
    }
    int clrParent = -1;
    const qint64 clr = clrRva && clrSize >= 72 ? toFile(clrRva, &clrParent) : -1;
    if (clr >= 0 && clr + 72 <= size && !b.stop()) {
        const int header = b.section(QStringLiteral("CLR runtime header (.NET)"), BinaryCategory::Header, clr, clr + 72, clrParent);
        b.numberField(QStringLiteral("Size"), clr, 4, false, header);
        b.numberField(QStringLiteral("MajorRuntimeVersion"), clr + 4, 2, false, header);
        b.numberField(QStringLiteral("MinorRuntimeVersion"), clr + 6, 2, false, header);
        const quint64 metadataRva = b.numberField(QStringLiteral("MetaDataRVA"), clr + 8, 4, false, header);
        const quint64 metadataSize = b.numberField(QStringLiteral("MetaDataSize"), clr + 12, 4, false, header);
        const quint64 flags = b.number(clr + 16, 4, false);
        QStringList flagNames;
        for (const auto &[flag, name] : {std::pair<quint64, const char *>{0x1, "IL only"}, {0x2, "32-bit required"}, {0x8, "strong name signed"},
                                         {0x10, "native entry point"}, {0x20000, "32-bit preferred"}})
            if (flags & flag)
                flagNames << QString::fromLatin1(name);
        b.numberField(QStringLiteral("Flags"), clr + 16, 4, false, header, false, flagNames.join(QStringLiteral(", ")));
        b.numberField(QStringLiteral("EntryPointToken"), clr + 20, 4, false, header);
        const char *directories[] = {"Resources", "StrongNameSignature", "CodeManagerTable", "VTableFixups", "ExportAddressTableJumps",
                                     "ManagedNativeHeader"};
        for (int d = 0; d < 6; ++d) {
            const qint64 entry = clr + 24 + d * 8;
            b.field(QString::fromLatin1(directories[d]), QStringLiteral("UInt32 LE[2]"),
                    QStringLiteral("RVA 0x%1, %2 bytes").arg(QString::number(b.number(entry, 4, false), 16).toUpper()).arg(b.number(entry + 4, 4, false)),
                    entry, 8, header);
        }
        int metadataParent = -1;
        const qint64 root = toFile(metadataRva, &metadataParent);
        if (root >= 0 && b.number(root, 4, false) == 0x424A5342 && !b.stop()) { // "BSJB"
            const qint64 end = std::min<qint64>(size, root + qint64(metadataSize));
            const int metadata = b.section(QStringLiteral("Metadata"), BinaryCategory::Metadata, root, end, metadataParent);
            const qint64 versionLength = qint64(b.number(root + 12, 4, false));
            const qint64 afterVersion = root + 16 + std::min<qint64>(versionLength, 255);
            const int rootHeader = b.section(QStringLiteral("Metadata root"), BinaryCategory::Header, root, afterVersion + 4, metadata);
            b.textField(QStringLiteral("Signature"), root, 4, rootHeader);
            b.numberField(QStringLiteral("MajorVersion"), root + 4, 2, false, rootHeader);
            b.numberField(QStringLiteral("MinorVersion"), root + 6, 2, false, rootHeader);
            b.numberField(QStringLiteral("Reserved"), root + 8, 4, false, rootHeader);
            b.numberField(QStringLiteral("VersionLength"), root + 12, 4, false, rootHeader);
            b.textField(QStringLiteral("Version"), root + 16, afterVersion - root - 16, rootHeader);
            b.numberField(QStringLiteral("Flags"), afterVersion, 2, false, rootHeader);
            const int streams = int(std::min<quint64>(16, b.numberField(QStringLiteral("Streams"), afterVersion + 2, 2, false, rootHeader)));
            qint64 at = afterVersion + 4;
            for (int i = 0; i < streams && at + 8 < end && !b.stop(); ++i) {
                const quint64 offset = b.number(at, 4, false);
                const quint64 streamSize = b.number(at + 4, 4, false);
                QByteArray name = b.bytes(at + 8, 32);
                if (const qsizetype nul = name.indexOf('\0'); nul >= 0)
                    name.truncate(nul);
                const qint64 headerEnd = at + 8 + (name.size() + 4) / 4 * 4;
                const int streamHeader = b.section(QStringLiteral("Stream header %1").arg(QString::fromLatin1(name)), BinaryCategory::Index, at,
                                                   headerEnd, metadata);
                b.numberField(QStringLiteral("Offset"), at, 4, false, streamHeader);
                b.numberField(QStringLiteral("Size"), at + 4, 4, false, streamHeader);
                b.textField(QStringLiteral("Name"), at + 8, headerEnd - at - 8, streamHeader);
                const qint64 streamStart = root + qint64(offset);
                if (streamSize > 0 && streamStart < end) {
                    static const QHash<QByteArray, QString> meanings{
                        {"#~", QStringLiteral("tables")}, {"#-", QStringLiteral("tables, uncompressed")}, {"#Strings", QStringLiteral("names")},
                        {"#US", QStringLiteral("user strings")}, {"#GUID", QStringLiteral("GUIDs")}, {"#Blob", QStringLiteral("signatures and values")}};
                    const QString meaning = meanings.value(name);
                    b.section(QStringLiteral("%1 stream%2").arg(QString::fromLatin1(name), meaning.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(meaning)),
                              name == "#Strings" || name == "#US" ? BinaryCategory::Text : BinaryCategory::Data, streamStart,
                              std::min(end, streamStart + qint64(streamSize)), metadata);
                }
                at = headerEnd;
            }
        }
    }
    return b.finish();
}

} // namespace wplus::binary
