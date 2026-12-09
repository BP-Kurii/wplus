#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace wplus {

// Patches of a binary file: which bytes differ from the file on disk, at the same
// offsets (as a disassembler records them), and the patch files of IDA (.dif) and IPS.

struct BytePatch
{
    qint64 offset = 0;
    QByteArray original; // the bytes before (shorter or empty past the original's end; empty in IPS)
    QByteArray patched;  // the bytes now
};

struct PatchList
{
    std::vector<BytePatch> patches; // by offset, runs of neighbouring changed bytes
    qint64 originalSize = 0;
    qint64 patchedSize = 0;
    bool complete = true; // false: stopped after `maxChanged` bytes
};

using PatchReader = std::function<QByteArray(qint64 offset, qint64 length)>;

// Compares `patched` with `original` byte by byte at the same offsets. Only `ranges` (offsets of
// `patched`, [start, end)) are compared when given (the parts of a document that may differ);
// bytes past the original's end are one patch. Nullopt when cancelled.
WPLUS_CORE_EXPORT std::optional<PatchList> comparePatches(const PatchReader &original, qint64 originalSize,
                                                         const PatchReader &patched, qint64 patchedSize,
                                                         const std::atomic_bool &cancelled,
                                                         const std::vector<std::pair<qint64, qint64>> *ranges = nullptr,
                                                         qint64 maxChanged = 1000000);

// What a patch file asks for: bytes to write (with the expected old bytes, if the format has
// them) and, for IPS, a new size of the file.
struct PatchImport
{
    std::vector<BytePatch> patches;
    std::optional<qint64> truncateTo;
};

// IDA's "Produce file > Create DIF file": one line "OFFSET: OLD NEW" per byte; `fileName` goes
// into the header. Only bytes inside the original (IDA cannot grow a file).
WPLUS_CORE_EXPORT QByteArray writeIdaDif(const PatchList &list, const QString &fileName, qint64 offsetBase = 0);
WPLUS_CORE_EXPORT std::optional<PatchImport> readIdaDif(const QByteArray &text, QString *error);

// IPS ("PATCH", records of 24-bit offset, 16-bit size, data or a run, "EOF", optional 24-bit
// truncation). Offsets must stay below 16 MiB; nullopt with `error` otherwise.
WPLUS_CORE_EXPORT std::optional<QByteArray> writeIps(const PatchList &list, QString *error, qint64 offsetBase = 0);
WPLUS_CORE_EXPORT std::optional<PatchImport> readIps(const QByteArray &data, QString *error);

} // namespace wplus
