#pragma once

#include "ArchiveInput.h"

#include <QDateTime>
#include <QString>

#include <atomic>
#include <functional>
#include <vector>

namespace wplus::archives {

// One file or folder in an archive.
struct ArchiveEntry
{
    QString path;          // folders separated by '/', no '/' at the end
    qint64 size = -1;      // unpacked; -1: unknown
    qint64 packedSize = -1; // -1: unknown (e.g. CAB, TAR inside GZIP)
    QDateTime modified;    // invalid: unknown
    QString method;        // "Deflate", "Store", ...
    QString link;          // the target of a link
    qint64 offset = -1;    // where its header starts in the file; -1: inside compressed data
    bool directory = false;
    bool encrypted = false;
    bool hasCrc = false;
    quint32 crc = 0;       // CRC-32 of the content (ZIP, 7z), checked when unpacked
    bool crc16 = false;    // `crc` is LHA's CRC-16 instead
    int data = -1;         // its content: ArchiveListing::data; -1: none (folders, links) or unknown
    qint64 dataOffset = 0; // where it starts in that data, unpacked (solid archives, TAR in GZIP)
};

// Packed bytes and how they unpack: the data of one file, or a stream that
// several files share (a solid 7z folder, the TAR inside a GZIP file, a CAB folder, a solid
// NSIS installer). The first coder reads the packed bytes, each further one the output before.
struct PackedData
{
    enum class Method : quint8 {
        Store, Deflate, Gzip, Xz, Bzip2, NsisBzip2, NsisLzma, Lzma, Lzma2, ZipLzma, X86, CabStore, CabMsZip,
        OleStream, Lzh, ArjFastest, Zstd, CabLzx, Lz4, Lz4Frame, Ppmd7, Ppmd8, CabQuantum, LzhOld,
    };
    struct Coder
    {
        Method method = Method::Store;
        QByteArray properties; // LZMA: 5 bytes, LZMA2: 1, CAB: blocks (2), reserve (1), LZX window bits (1), OLE: entry (4),
                               // Lzh: dictionary bits (1), Ppmd7: order (1), memory (4)
        qint64 size = -1;      // what it puts out; -1: unknown
    };
    qint64 offset = -1;   // where the packed bytes start: in the file, or in `inside`'s content
    qint64 size = -1;     // their length; -1: up to the end
    std::vector<Coder> coders;
    int inside = -1;      // another PackedData (an OLE stream) that holds these bytes; -1: the file
    bool zipHeader = false; // `offset` is a ZIP local header, the data follows it
    QString unsupported;  // why we cannot unpack it (a method, encryption); empty: we can
    QByteArray content;   // made by the listing itself (the decompiled script of an NSIS installer):
                          // the bytes that are read instead of the file's; offset 0, coder Store
};

// Helpers of the listings: DOS date and time (invalid ones give an invalid QDateTime), Unix
// seconds and Windows FILETIME ticks (0 or less: unknown), a path with '/' between folders and
// none at the start or the end.
QDateTime dosTime(quint16 date, quint16 time);
QDateTime unixTime(qint64 seconds);
QDateTime fileTime(quint64 ticks);
QString cleanPath(QString path, bool backslashes);

// The sentences of PackedData::unsupported.
QString encryptedFile();
QString unsupportedMethod(const QString &method);
QString splitFile(); // continued in another part (volume) of the archive

// Archives are recognized by their content, never by the file name: Office files,
// JAR/APK and save games are ZIP archives under other names.
// Program: a Windows program that may carry archives (self-extracting archives, installers),
// searched for when listed. Nsis/NsisBi: what a program turned out to be (an NSIS installer,
// NSISBI: the same with 64-bit sizes); listing one again searches the program. TarXz,
// TarBzip2 and TarZstd: what an Xz, Bzip2 or Zstd file turned out to hold. CompoundFile: an OLE file (MSI, old
// Office files); Msi when it is an installer package.
enum class ArchiveKind { None, Zip, Tar, TarGzip, Gzip, Rar4, Rar5, Cab, SevenZip, Xz, Bzip2, Zstd, Program, Nsis, NsisBi, TarXz, TarBzip2,
                         CompoundFile, Msi, Iso, Arj, Lzh, TarZstd, Lz4, TarLz4 };

struct ArchiveListing
{
    ArchiveKind kind = ArchiveKind::None; // for a program: the archive found in it (Program: several)
    std::vector<ArchiveEntry> entries;
    std::vector<PackedData> data; // what ArchiveEntry::data points to
    QString error; // why nothing (more) could be listed
    QString note;  // a hint shown above the list
};

// Whether a file that is no archive itself may carry some (a Windows program); listing it with
// ArchiveKind::Program searches them: after the program's sections (self-extracting RAR, 7z,
// CAB, ZIP, also before a signature), in its resources (IExpress) and one after another (WiX
// Burn containers). NSIS and NSISBI installers (Deflate, LZMA, BZIP2) are listed from their
// script (SetOutPath, File);
// Inno Setup installers are named. Nothing found: kind None.
bool mayHoldArchives(QByteArrayView head);

// How many bytes from the start detectArchive needs: ISO images name their file system at 32 KB.
constexpr qint64 kDetectionHead = 34816;

// The kind from the first bytes (`head`, kDetectionHead of them) and, for archives appended to a
// program (self-extracting ZIP), the last bytes of the file (`tail`, up to 64 KB + 22).
// Gzip, Xz, Bzip2, Zstd and Lz4 may turn out to be TarGzip, TarXz, TarBzip2, TarZstd and TarLz4 when listed.
ArchiveKind detectArchive(QByteArrayView head, QByteArrayView tail = {});
// The kind's name for the user, e.g. "ZIP", "TAR + GZIP".
QString kindName(ArchiveKind kind);

// Lists the archive (on a worker thread). `fileName` only names the single file of a .gz/.xz
// without a stored name. `progress` gets the bytes of the file read so far, now and then.
ArchiveListing listArchive(ArchiveKind kind, const QString &fileName, qint64 size, const Reader &read,
                           const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress = {});

} // namespace wplus::archives
