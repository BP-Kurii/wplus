#pragma once

#include "core/wplus_core_export.h"

#include <QList>
#include <QString>

#include <atomic>
#include <functional>

namespace wplus {

class PieceTable;

// View → Strings: the readable strings of a binary file, like `strings` or FLOSS's
// static strings. Runs on a worker thread over a snapshot, block by block.
struct FoundString
{
    qint64 offset = 0; // first byte
    qint64 length = 0; // in bytes (UTF-16: twice the characters)
    bool utf16 = false;
    QString text;      // at most StringScanOptions::maxTextLength characters, then "…"
};

struct StringScanOptions
{
    int minLength = 4;      // characters
    bool ascii = true;      // printable ASCII (and tab)
    bool utf16 = true;      // the same characters as UTF-16 little endian, at any alignment
    int maxTextLength = 1000;
    qint64 maxResults = 1000000; // the scan stops there
};

// Calls `found` with batches in rising offset order (within a batch); returns false when
// cancelled, true at the end (also when maxResults stopped it).
WPLUS_CORE_EXPORT bool scanStrings(const PieceTable &text, const StringScanOptions &options,
                                   const std::atomic_bool *cancelled,
                                   const std::function<void(QList<FoundString> &&)> &found);

} // namespace wplus
