#include "SevenZip.h"

#include "ArchiveData.h"

#include <QCoreApplication>

#include <algorithm>

#include <memory>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

// The property ids of a 7z header.
enum : quint8 {
    kEnd = 0x00, kHeader = 0x01, kArchiveProperties = 0x02, kAdditionalStreams = 0x03, kMainStreams = 0x04,
    kFilesInfo = 0x05, kPackInfo = 0x06, kUnpackInfo = 0x07, kSubStreams = 0x08, kSize = 0x09, kCrc = 0x0A,
    kFolder = 0x0B, kCodersUnpackSize = 0x0C, kNumUnpackStream = 0x0D, kEmptyStream = 0x0E, kEmptyFile = 0x0F,
    kName = 0x11, kModified = 0x14, kAttributes = 0x15, kEncodedHeader = 0x17,
};

// Reads the numbers and fields of a header; `bad` once anything is out of bounds.
struct Cursor
{
    explicit Cursor(QByteArray data)
        : d(std::move(data))
    {
    }
    int byte()
    {
        if (at >= d.size()) {
            bad = true;
            return 0;
        }
        return uchar(d[at++]);
    }
    // 7z's numbers: the leading one bits of the first byte say how many bytes follow.
    quint64 number()
    {
        const int first = byte();
        quint64 value = 0;
        int mask = 0x80;
        for (int i = 0; i < 8; ++i) {
            if (!(first & mask))
                return value | (quint64(first & (mask - 1)) << (8 * i));
            value |= quint64(byte()) << (8 * i);
            mask >>= 1;
        }
        return value;
    }
    // A count that has to fit into what is left (each item takes at least a byte or a bit).
    qsizetype count(qint64 perByte = 1)
    {
        const quint64 n = number();
        if (n > quint64(d.size() - at) * quint64(perByte) + 8) {
            bad = true;
            return 0;
        }
        return qsizetype(n);
    }
    QByteArray bytes(qint64 n)
    {
        if (n < 0 || n > d.size() - at) {
            bad = true;
            return {};
        }
        const QByteArray out = d.mid(at, qsizetype(n));
        at += qsizetype(n);
        return out;
    }
    std::vector<bool> bits(qsizetype n)
    {
        std::vector<bool> out(static_cast<size_t>(n));
        int current = 0;
        for (qsizetype i = 0; i < n; ++i) {
            if (i % 8 == 0)
                current = byte();
            out[size_t(i)] = current & (0x80 >> (i % 8));
        }
        return out;
    }
    std::vector<bool> definedBits(qsizetype n) // "all defined" or a bit field
    {
        return byte() ? std::vector<bool>(size_t(n), true) : bits(n);
    }
    void skipData() { bytes(qint64(number())); }

    QByteArray d;
    qsizetype at = 0;
    bool bad = false;
};

struct Coder
{
    QByteArray id;
    quint64 inStreams = 1;
    quint64 outStreams = 1;
    QByteArray properties;
};

struct Folder
{
    std::vector<Coder> coders;
    std::vector<std::pair<quint64, quint64>> bindPairs; // in index, out index
    std::vector<quint64> packed;                        // in indexes read from pack streams
    std::vector<quint64> unpackSizes;                   // per out stream
    quint64 crc = 0;
    bool hasCrc = false;
    quint64 streams = 1; // files in it

    quint64 unpackSize() const // of the out stream no coder reads
    {
        for (size_t i = unpackSizes.size(); i-- > 0;)
            if (std::none_of(bindPairs.begin(), bindPairs.end(), [i](const auto &pair) { return pair.second == i; }))
                return unpackSizes[i];
        return 0;
    }
};

struct StreamsInfo
{
    quint64 packPosition = 0;
    std::vector<quint64> packSizes;
    std::vector<Folder> folders;
    std::vector<quint64> sizes; // of each file's stream, folder by folder
    std::vector<quint32> crcs;  // the same, where hasCrcs says so
    std::vector<bool> hasCrcs;
};

QString coderName(const QByteArray &id)
{
    static const std::vector<std::pair<QByteArray, const char *>> kNames = {
        {QByteArray("\x00", 1), "Copy"}, {QByteArray("\x03\x01\x01", 3), "LZMA"}, {QByteArray("\x21", 1), "LZMA2"},
        {QByteArray("\x03\x04\x01", 3), "PPMd"}, {QByteArray("\x04\x02\x02", 3), "BZip2"},
        {QByteArray("\x04\x01\x08", 3), "Deflate"}, {QByteArray("\x04\x01\x09", 3), "Deflate64"},
        {QByteArray("\x03\x03\x01\x03", 4), "BCJ"}, {QByteArray("\x03\x03\x01\x1B", 4), "BCJ2"},
        {QByteArray("\x03\x03\x02\x05", 4), "PPC"}, {QByteArray("\x03\x03\x04\x01", 4), "IA64"},
        {QByteArray("\x03\x03\x05\x01", 4), "ARM"}, {QByteArray("\x03\x03\x07\x01", 4), "ARMT"},
        {QByteArray("\x03\x03\x08\x05", 4), "SPARC"}, {QByteArray("\x03", 1), "Delta"}, {QByteArray("\x0A", 1), "ARM64"},
        {QByteArray("\x0B", 1), "RISCV"}, {QByteArray("\x06\xF1\x07\x01", 4), "AES"}, {QByteArray("\x04\xF7\x11\x01", 4), "Zstd"},
    };
    for (const auto &[bytes, name] : kNames)
        if (bytes == id)
            return QString::fromLatin1(name);
    return QString::fromLatin1(id.toHex().toUpper());
}

bool isAes(const QByteArray &id)
{
    return id == QByteArray("\x06\xF1\x07\x01", 4);
}

std::vector<quint32> digests(Cursor &in, qsizetype n, std::vector<bool> *defined = nullptr)
{
    const std::vector<bool> present = in.definedBits(n);
    std::vector<quint32> values(static_cast<size_t>(n));
    for (qsizetype i = 0; i < n && !in.bad; ++i)
        if (present[size_t(i)])
            values[size_t(i)] = quint32(le(in.bytes(4), 0, 4));
    if (defined)
        *defined = present;
    return values;
}

void readFolder(Cursor &in, Folder &folder)
{
    const qsizetype coders = in.count();
    if (coders == 0 || coders > 64) {
        in.bad = true;
        return;
    }
    quint64 inTotal = 0, outTotal = 0;
    for (qsizetype i = 0; i < coders && !in.bad; ++i) {
        const int flags = in.byte();
        Coder coder;
        coder.id = in.bytes(flags & 0x0F);
        if (flags & 0x10) {
            coder.inStreams = in.number();
            coder.outStreams = in.number();
            if (coder.inStreams > 64 || coder.outStreams > 64)
                in.bad = true;
        }
        if (flags & 0x20)
            coder.properties = in.bytes(qint64(in.number()));
        if (flags & 0x80) // alternative methods: never written
            in.bad = true;
        inTotal += coder.inStreams;
        outTotal += coder.outStreams;
        folder.coders.push_back(coder);
    }
    if (outTotal == 0 || in.bad) {
        in.bad = true;
        return;
    }
    for (quint64 i = 0; i + 1 < outTotal && !in.bad; ++i) {
        const quint64 inIndex = in.number();
        const quint64 outIndex = in.number();
        folder.bindPairs.emplace_back(inIndex, outIndex);
    }
    const quint64 packedCount = inTotal - (outTotal - 1);
    if (packedCount == 1) {
        for (quint64 i = 0; i < inTotal; ++i)
            if (std::none_of(folder.bindPairs.begin(), folder.bindPairs.end(), [i](const auto &pair) { return pair.first == i; })) {
                folder.packed.push_back(i);
                break;
            }
    } else {
        for (quint64 i = 0; i < packedCount && !in.bad && i < 64; ++i)
            folder.packed.push_back(in.number());
    }
    folder.unpackSizes.resize(size_t(outTotal));
}

void readStreamsInfo(Cursor &in, StreamsInfo &info)
{
    bool subStreams = false;
    for (int type = in.byte(); type != kEnd && !in.bad; type = in.byte()) {
        if (type == kPackInfo) {
            info.packPosition = in.number();
            const qsizetype n = in.count();
            for (int t = in.byte(); t != kEnd && !in.bad; t = in.byte()) {
                if (t == kSize) {
                    for (qsizetype i = 0; i < n && !in.bad; ++i)
                        info.packSizes.push_back(in.number());
                } else if (t == kCrc) {
                    digests(in, n);
                } else {
                    in.skipData();
                }
            }
        } else if (type == kUnpackInfo) {
            if (in.byte() != kFolder) {
                in.bad = true;
                return;
            }
            const qsizetype n = in.count();
            if (in.byte() != 0) { // folders elsewhere: never written
                in.bad = true;
                return;
            }
            info.folders.resize(size_t(n));
            for (Folder &folder : info.folders)
                if (!in.bad)
                    readFolder(in, folder);
            if (in.byte() != kCodersUnpackSize) {
                in.bad = true;
                return;
            }
            for (Folder &folder : info.folders)
                for (quint64 &size : folder.unpackSizes)
                    size = in.number();
            for (int t = in.byte(); t != kEnd && !in.bad; t = in.byte()) {
                if (t == kCrc) {
                    std::vector<bool> defined;
                    const std::vector<quint32> crcs = digests(in, n, &defined);
                    for (qsizetype i = 0; i < n && !in.bad; ++i) {
                        info.folders[size_t(i)].hasCrc = defined[size_t(i)];
                        info.folders[size_t(i)].crc = crcs[size_t(i)];
                    }
                } else {
                    in.skipData();
                }
            }
        } else if (type == kSubStreams) {
            subStreams = true;
            int t = in.byte();
            if (t == kNumUnpackStream) {
                for (Folder &folder : info.folders)
                    folder.streams = in.number();
                t = in.byte();
            }
            for (const Folder &folder : info.folders) {
                if (folder.streams == 0)
                    continue;
                quint64 sum = 0;
                if (t == kSize)
                    for (quint64 i = 0; i + 1 < folder.streams && !in.bad; ++i) {
                        const quint64 size = in.number();
                        info.sizes.push_back(size);
                        sum += size;
                    }
                else if (folder.streams > 1)
                    in.bad = true;
                if (in.bad || sum > folder.unpackSize()) {
                    in.bad = true;
                    return;
                }
                info.sizes.push_back(folder.unpackSize() - sum);
            }
            if (t == kSize)
                t = in.byte();
            // Checksums: a folder with one file and its own CRC gives it; the others are listed.
            std::vector<quint32> listed;
            std::vector<bool> listedDefined;
            for (; t != kEnd && !in.bad; t = in.byte()) {
                if (t == kCrc) {
                    qsizetype unknown = 0;
                    for (const Folder &folder : info.folders)
                        if (!(folder.streams == 1 && folder.hasCrc))
                            unknown += qsizetype(folder.streams);
                    listed = digests(in, unknown, &listedDefined);
                } else {
                    in.skipData();
                }
            }
            size_t next = 0;
            for (const Folder &folder : info.folders) {
                for (quint64 i = 0; i < folder.streams; ++i) {
                    if (folder.streams == 1 && folder.hasCrc) {
                        info.crcs.push_back(quint32(folder.crc));
                        info.hasCrcs.push_back(true);
                    } else {
                        const bool known = next < listed.size() && listedDefined[next];
                        info.crcs.push_back(known ? listed[next] : 0);
                        info.hasCrcs.push_back(known);
                        ++next;
                    }
                }
            }
        } else {
            in.bad = true;
        }
    }
    if (!subStreams)
        for (const Folder &folder : info.folders) {
            info.sizes.push_back(folder.unpackSize());
            info.crcs.push_back(quint32(folder.crc));
            info.hasCrcs.push_back(folder.hasCrc);
        }
}

// A folder as PackedData: its coders in the order they run (the one reading the pack stream
// first), when each takes one stream; else `unsupported` names what is missing (an empty
// `unsupported` and no coders: the folder is damaged). `missing`: the coder we lack.
PackedData folderData(const Folder &folder, QString *missing = nullptr)
{
    PackedData data;
    const auto lacking = [&](const QString &name) {
        data.coders.clear();
        data.unsupported = unsupportedMethod(name);
        if (missing)
            *missing = name;
        return data;
    };
    for (const Coder &coder : folder.coders) {
        if (isAes(coder.id)) {
            data.unsupported = encryptedFile();
            return data;
        }
        if (coder.inStreams != 1 || coder.outStreams != 1)
            return lacking(coderName(coder.id));
    }
    if (folder.packed.size() != 1)
        return data;
    using M = PackedData::Method;
    quint64 index = folder.packed[0];
    for (size_t steps = 0; steps < folder.coders.size(); ++steps) {
        if (index >= folder.coders.size() || index >= folder.unpackSizes.size()) {
            data.coders.clear();
            return data;
        }
        const Coder &coder = folder.coders[size_t(index)];
        const qint64 size = qint64(folder.unpackSizes[size_t(index)]);
        const QString name = coderName(coder.id);
        const bool first = data.coders.empty();
        if (first && name == QLatin1String("Copy"))
            data.coders.push_back({M::Store, {}, size});
        else if (first && name == QLatin1String("LZMA") && coder.properties.size() >= 5)
            data.coders.push_back({M::Lzma, coder.properties, size});
        else if (first && name == QLatin1String("LZMA2") && coder.properties.size() >= 1)
            data.coders.push_back({M::Lzma2, coder.properties, size});
        else if (first && name == QLatin1String("Deflate"))
            data.coders.push_back({M::Deflate, {}, size});
        else if (first && name == QLatin1String("PPMd") && coder.properties.size() >= 5)
            data.coders.push_back({M::Ppmd7, coder.properties, size});
        else if (first && name == QLatin1String("BZip2"))
            data.coders.push_back({M::Bzip2, {}, size});
        else if (!first && name == QLatin1String("BCJ"))
            data.coders.push_back({M::X86, {}, size});
        else
            return lacking(name);
        // The coder that reads this one's output.
        const auto next = std::find_if(folder.bindPairs.begin(), folder.bindPairs.end(),
                                       [index](const auto &pair) { return pair.second == index; });
        if (next == folder.bindPairs.end())
            return data;
        index = next->first;
    }
    data.coders.clear();
    return data;
}

// A decoder for the header's folder. Empty with `error` set if it cannot.
std::unique_ptr<Decoder> folderDecoder(const Folder &folder, ByteInput &input, QString &error)
{
    QString missing;
    const PackedData data = folderData(folder, &missing);
    if (data.unsupported == encryptedFile()) {
        error = tr("The file names are encrypted: they can only be listed with the password.");
        return nullptr;
    }
    if (data.coders.empty()) {
        if (!missing.isEmpty())
            error = tr("The archive's directory is compressed with %1, which is not supported.").arg(missing);
        return nullptr;
    }
    return chainDecoder(data.coders, input, error);
}

void listFiles(Cursor &in, const StreamsInfo &info, ArchiveListing &listing)
{
    const qsizetype files = in.count();
    std::vector<bool> emptyStream(static_cast<size_t>(files)), emptyFile, defined;
    std::vector<QString> names;
    std::vector<quint64> modified(static_cast<size_t>(files));
    std::vector<bool> hasModified(static_cast<size_t>(files));
    std::vector<quint32> attributes(static_cast<size_t>(files));
    std::vector<bool> hasAttributes(static_cast<size_t>(files));
    qsizetype empties = 0;
    for (quint64 type = in.number(); type != kEnd && !in.bad; type = in.number()) {
        Cursor property(in.bytes(qint64(in.number())));
        switch (type) {
        case kEmptyStream:
            emptyStream = property.bits(files);
            empties = qsizetype(std::count(emptyStream.begin(), emptyStream.end(), true));
            break;
        case kEmptyFile:
            emptyFile = property.bits(empties);
            break;
        case kName: {
            if (property.byte() != 0) // names elsewhere: never written
                break;
            QString name;
            while (property.at + 1 < property.d.size()) {
                const char16_t unit = char16_t(le(property.d, property.at, 2));
                property.at += 2;
                if (unit == 0) {
                    names.push_back(name);
                    name.clear();
                } else {
                    name += QChar(unit);
                }
            }
            break;
        }
        case kModified:
        case kAttributes: {
            const std::vector<bool> present = property.definedBits(files);
            if (property.byte() != 0)
                break;
            for (qsizetype i = 0; i < files && !property.bad; ++i) {
                if (!present[size_t(i)])
                    continue;
                if (type == kModified) {
                    hasModified[size_t(i)] = true;
                    modified[size_t(i)] = le(property.bytes(8), 0, 8);
                } else {
                    hasAttributes[size_t(i)] = true;
                    attributes[size_t(i)] = quint32(le(property.bytes(4), 0, 4));
                }
            }
            break;
        }
        default:
            break;
        }
    }
    if (in.bad) {
        listing.error = tr("The archive's directory is damaged.");
        return;
    }

    // Which folder each file with data is in, and where that folder's pack streams start.
    std::vector<qint64> packStart;
    qint64 position = 32 + qint64(info.packPosition);
    for (const quint64 size : info.packSizes) {
        packStart.push_back(position);
        position += qint64(size);
    }
    // Each folder's packed data: where its pack streams start, their length, its coders.
    const int firstData = int(listing.data.size());
    for (size_t f = 0, pack = 0; f < info.folders.size(); ++f) {
        PackedData data = folderData(info.folders[f]);
        if (data.coders.empty() && data.unsupported.isEmpty())
            data.unsupported = tr("The archive's directory is damaged.");
        if (pack < packStart.size()) {
            data.offset = packStart[pack];
            data.size = 0;
            for (size_t k = 0; k < info.folders[f].packed.size() && pack + k < info.packSizes.size(); ++k)
                data.size += qint64(info.packSizes[pack + k]);
        }
        pack += info.folders[f].packed.size();
        listing.data.push_back(std::move(data));
    }
    size_t folder = 0, inFolder = 0, stream = 0, firstPack = 0;
    qint64 folderOffset = 0; // of the next file in its folder's unpacked data
    const auto skipEmptyFolders = [&] {
        while (folder < info.folders.size() && inFolder >= info.folders[folder].streams) {
            firstPack += info.folders[folder].packed.size();
            ++folder;
            inFolder = 0;
            folderOffset = 0;
        }
    };
    qsizetype emptyIndex = 0;
    for (qsizetype i = 0; i < files; ++i) {
        ArchiveEntry entry;
        entry.path = size_t(i) < names.size() ? names[size_t(i)] : QString();
        entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (hasModified[size_t(i)])
            entry.modified = fileTime(modified[size_t(i)]);
        const bool directoryAttribute = hasAttributes[size_t(i)] && (attributes[size_t(i)] & 0x10);
        if (emptyStream[size_t(i)]) {
            const bool file = size_t(emptyIndex) < emptyFile.size() && emptyFile[size_t(emptyIndex)];
            ++emptyIndex;
            entry.directory = !file || directoryAttribute;
            entry.size = entry.directory ? -1 : 0;
            if (!entry.directory)
                entry.packedSize = 0;
        } else {
            skipEmptyFolders();
            if (folder >= info.folders.size() || stream >= info.sizes.size()) {
                listing.error = tr("The archive's directory is damaged.");
                return;
            }
            const Folder &f = info.folders[folder];
            entry.hasCrc = stream < info.hasCrcs.size() && info.hasCrcs[stream];
            entry.crc = entry.hasCrc ? info.crcs[stream] : 0;
            entry.size = qint64(info.sizes[stream++]);
            entry.data = firstData + int(folder);
            entry.dataOffset = folderOffset;
            folderOffset += entry.size;
            QStringList methods;
            for (const Coder &coder : f.coders) { // as 7-Zip shows them: the last coder first
                methods.prepend(coderName(coder.id));
                entry.encrypted = entry.encrypted || isAes(coder.id);
            }
            entry.method = methods.join(QLatin1Char(' '));
            if (f.streams == 1 && firstPack < packStart.size()) { // its own data: where it starts, how large
                entry.offset = packStart[firstPack];
                entry.packedSize = 0;
                for (size_t k = 0; k < f.packed.size() && firstPack + k < info.packSizes.size(); ++k)
                    entry.packedSize += qint64(info.packSizes[firstPack + k]);
            }
            ++inFolder;
        }
        if (!entry.path.isEmpty())
            listing.entries.push_back(entry);
    }
}

} // namespace

void listSevenZip(qint64 size, const Reader &read, ArchiveListing &listing, const std::atomic_bool &cancelled)
{
    const QByteArray start = read(0, 32);
    const qint64 nextOffset = qint64(le(start, 12, 8));
    const qint64 nextSize = qint64(le(start, 20, 8));
    if (start.size() < 32) {
        listing.error = tr("The archive's directory is missing: the file is incomplete or damaged.");
        return;
    }
    if (nextSize == 0)
        return; // an empty archive
    if (nextOffset < 0 || nextSize < 0 || nextSize > (qint64(1) << 30) || 32 + nextOffset + nextSize > size) {
        listing.error = tr("The archive's directory is missing: the file is incomplete or damaged.");
        return;
    }
    QByteArray header = read(32 + nextOffset, nextSize);
    Crc32 crc;
    crc.add(header.constData(), header.size());
    if (header.size() != nextSize || crc.value() != quint32(le(start, 28, 4))) {
        listing.error = tr("The archive's directory is damaged.");
        return;
    }
    // An encoded header: the real one is packed like the files (normally with LZMA).
    for (int round = 0; round < 4 && !header.isEmpty() && uchar(header[0]) == kEncodedHeader && !cancelled; ++round) {
        Cursor in(header);
        in.byte();
        StreamsInfo info;
        readStreamsInfo(in, info);
        if (in.bad || info.folders.empty() || info.packSizes.empty()) {
            listing.error = tr("The archive's directory is damaged.");
            return;
        }
        const Folder &folder = info.folders[0];
        const qint64 packStart = 32 + qint64(info.packPosition);
        ByteInput input(read, packStart, std::min<qint64>(size, packStart + qint64(info.packSizes[0])));
        QString error;
        const std::unique_ptr<Decoder> decoder = folderDecoder(folder, input, error);
        if (!decoder) {
            listing.error = error.isEmpty() ? tr("The archive's directory is damaged.") : error;
            return;
        }
        const quint64 unpacked = folder.unpackSize();
        if (unpacked > (quint64(1) << 30)) {
            listing.error = tr("The archive's directory is damaged.");
            return;
        }
        QByteArray decoded(qsizetype(unpacked), Qt::Uninitialized);
        Crc32 check;
        if (!decoder->readExactly(decoded.data(), decoded.size())) {
            listing.error = decoder->error().isEmpty() ? tr("The archive's directory is damaged.") : decoder->error();
            return;
        }
        check.add(decoded.constData(), decoded.size());
        if (folder.hasCrc && check.value() != quint32(folder.crc)) {
            listing.error = tr("The archive's directory is damaged.");
            return;
        }
        header = decoded;
    }
    Cursor in(header);
    if (in.byte() != kHeader) {
        listing.error = tr("The archive's directory is damaged.");
        return;
    }
    StreamsInfo info;
    for (int type = in.byte(); type != kEnd && !in.bad; type = in.byte()) {
        if (type == kArchiveProperties) {
            for (int t = in.byte(); t != kEnd && !in.bad; t = in.byte())
                in.skipData();
        } else if (type == kAdditionalStreams) {
            StreamsInfo ignored;
            readStreamsInfo(in, ignored);
        } else if (type == kMainStreams) {
            readStreamsInfo(in, info);
        } else if (type == kFilesInfo) {
            listFiles(in, info, listing);
            return;
        } else {
            in.bad = true;
        }
    }
    if (in.bad)
        listing.error = tr("The archive's directory is damaged.");
}

} // namespace wplus::archives
