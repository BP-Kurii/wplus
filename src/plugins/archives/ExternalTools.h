#pragma once

#include "ArchiveData.h"

#include <QHash>
#include <QString>
#include <QStringList>

#include <atomic>
#include <vector>

// What our own decoders cannot unpack (RAR's compression, PPMd, Quantum, BCJ2 ...) goes
// through an installed unpacking program: one file at a time, never with a
// password (encrypted files stay refused). Console programs hand the file over through their
// standard output; WinRAR.exe and Bandizip only unpack into a folder, a temporary one here.
namespace wplus::archives {

// The programs, in the order they are tried.
enum class ToolKind {
    UnRar,      // RARLAB's unrar/rar (also UnRAR.exe beside WinRAR): RAR only, the reference
    SevenZip,   // 7-Zip (7z, 7zz, 7za; also the copy inside PeaZip)
    CabExtract, // cabextract (Linux): CAB with LZX and Quantum
    Unar,       // The Unarchiver (unar)
    Bsdtar,     // libarchive's tar: bsdtar, and tar.exe in Windows 10/11
    Unzip,      // Info-ZIP's unzip
    Zstd,       // zstd for .zst files
    WinRar,     // WinRAR.exe: everything WinRAR reads, into a folder, in the background
    Bandizip,   // Bandizip's bz.exe, into a folder
};

struct ExternalTool
{
    ToolKind kind;
    QString program;
};

// The user's choices (Preferences > Plugins > Archive Contents): tools switched off and own
// paths, both by `toolId`.
struct ToolSettings
{
    QStringList disabled;
    QHash<QString, QString> paths;
};

std::vector<ToolKind> allTools();
QString toolId(ToolKind kind);   // "unrar", "7zip", ... (settings, WPLUS_ARCHIVE_TOOLS)
QString toolName(ToolKind kind); // "7-Zip", "WinRAR", ...
// The archive kinds a tool may unpack files of.
bool toolReads(ToolKind kind, ArchiveKind archive);
// Where the tool is installed, found on PATH and in the usual folders; empty: not found.
QString findTool(ToolKind kind);

// The usable tools in the order they are tried. WPLUS_ARCHIVE_TOOLS replaces the search (tests):
// "none", or a comma-separated list of ids, each optionally "=path".
std::vector<ExternalTool> externalTools(const ToolSettings &settings = {});

// Whether an installed program may unpack this entry where we cannot: a method we lack (not
// encryption, not a split file), in an archive kind some tool reads.
bool mayUnpackExternally(const ArchiveListing &listing, int entry);
// The tools of `tools` that read this entry's archive kind.
std::vector<ExternalTool> toolsFor(const std::vector<ExternalTool> &tools, const ArchiveListing &listing, int entry);
// The names of all tools that read this archive kind (to say what could be installed).
QStringList toolNamesFor(ArchiveKind archive);

// Unpacks `entryPath` of the archive file `archive` through `tool` into `sink`. False and `error`
// set if it did not work.
bool unpackWithTool(const ExternalTool &tool, const QString &archive, const QString &entryPath, const Sink &sink,
                    const std::atomic_bool &cancelled, QString &error);

// For programs that only unpack into a folder: runs `program` with `arguments(folder)` for a new
// temporary folder, then reads the file it wrote there (`entryPath`, or the only file) into
// `sink`. The folder is removed afterwards.
bool unpackThroughFolder(const QString &name, const QString &program, const std::function<QStringList(const QString &folder)> &arguments,
                         const QString &entryPath, const Sink &sink, const std::atomic_bool &cancelled, QString &error);

} // namespace wplus::archives
