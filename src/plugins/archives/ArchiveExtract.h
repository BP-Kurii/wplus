#pragma once

#include "ArchiveData.h"
#include "ExternalTools.h"

#include <QStringList>

#include <atomic>
#include <memory>

// Files out of an archive onto the disk: Open (a temporary folder) and
// Extract (a folder the user picks). Our own decoders first, installed unpacking programs for what
// they cannot unpack (ExternalTools.h). Runs on a worker thread.
namespace wplus::archives {

struct ExtractJob
{
    std::shared_ptr<const ArchiveListing> listing;
    Reader read;
    qint64 fileSize = 0;
    QString archivePath;              // the archive on disk, for other programs; empty: none is asked
    std::vector<ExternalTool> tools; // installed unpacking programs, tried in this order
    // What to write: an entry and the file (or folder, for folders) to write it to.
    std::vector<std::pair<int, QString>> targets;
};

struct ExtractResult
{
    std::vector<std::pair<int, QString>> written; // files that were written
    QStringList errors;                           // "path: why", for those that were not
    bool cancelled = false;
};

// Writes the targets (existing files are replaced, folders made); each file appears only once
// complete. `progress` gets the bytes written so far.
ExtractResult extractFiles(const ExtractJob &job, const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress = {});

// A path inside an archive as a relative path that is safe on every system: no "..", no
// absolute paths, characters Windows forbids and its reserved names (CON, NUL ...) replaced.
QString safeRelativePath(const QString &archivePath);

} // namespace wplus::archives
