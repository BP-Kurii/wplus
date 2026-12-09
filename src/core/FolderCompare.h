#pragma once

#include "core/wplus_core_export.h"

#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <vector>

namespace wplus {

// Folder comparison: two folders side by side, like WinMerge. Runs on a worker thread
// (QtCore only); the panel in src/app shows the result as a tree.
struct FolderCompareOptions
{
    QStringList skipFolders;    // folder names left out (wildcards), e.g. .git;node_modules
    bool compareContents = true; // false: equal size and modification time count as identical
};

struct FolderEntry
{
    enum class Status : quint8 {
        Same,      // identical (a folder: everything in it)
        Different, // contents differ (a folder: something in it differs or is missing)
        LeftOnly,
        RightOnly,
        Error, // could not be read
    };
    QString name;
    bool folder = false;
    bool inLeft = false;
    bool inRight = false;
    qint64 leftSize = -1; // files only
    qint64 rightSize = -1;
    qint64 leftModified = 0; // ms since the epoch, UTC
    qint64 rightModified = 0;
    Status status = Status::Same;
    int parent = -1;
    std::vector<int> children; // folders first, then by name
    int differences = 0;       // folders: files below that are not identical
};

struct WPLUS_CORE_EXPORT FolderComparison
{
    QString left;
    QString right;
    std::vector<FolderEntry> entries; // [0] is the pair of roots
    bool cancelled = false;

    QString relativePath(int index) const; // with '/', empty for the roots
    QString leftPath(int index) const;
    QString rightPath(int index) const;
    // Files (not folders) with that status.
    int fileCount(FolderEntry::Status status) const;
};

// Progress: bytes compared so far and in all; during the scan total is 0.
using FolderCompareProgress = std::function<void(qint64 done, qint64 total)>;

WPLUS_CORE_EXPORT FolderComparison compareFolders(const QString &left, const QString &right,
                                                  const FolderCompareOptions &options, const std::atomic_bool &cancel,
                                                  const FolderCompareProgress &progress = {});

// Copying between the sides: the entries (files, or folders with everything in them)
// from one side to the same relative path on the other. A file there is replaced (through a
// temporary file beside it, so a failed copy leaves the old one); the modification time is kept,
// so a comparison by size and time sees them as identical. Never deletes anything.
enum class FolderSide : quint8 { Left, Right };

struct FolderCopyResult
{
    int copied = 0;      // files
    QStringList written; // the files written (target paths)
    QStringList failed;  // "path: reason"
    bool cancelled = false;
};

// The files and folders a copy of `entries` from `from` would write, and how
// many of them exist on the other side already (replaced).
struct FolderCopyPlan
{
    std::vector<int> files;   // entry indexes, each once
    std::vector<int> folders; // folders to make (also empty ones)
    int replaced = 0;
    qint64 bytes = 0;
};
WPLUS_CORE_EXPORT FolderCopyPlan planFolderCopy(const FolderComparison &comparison, const std::vector<int> &entries,
                                                FolderSide from);
WPLUS_CORE_EXPORT FolderCopyResult copyFolderEntries(const FolderComparison &comparison, const FolderCopyPlan &plan,
                                                     FolderSide from, const std::atomic_bool &cancel,
                                                     const FolderCompareProgress &progress = {});

// Byte by byte, in blocks; false with *error set when a file cannot be read.
WPLUS_CORE_EXPORT bool sameFileContents(const QString &a, const QString &b, const std::atomic_bool &cancel,
                                        bool *error = nullptr, const std::function<void(qint64)> &read = {});

} // namespace wplus
