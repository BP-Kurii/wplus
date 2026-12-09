#pragma once

#include "core/wplus_core_export.h"

#include "PieceTable.h"

#include <wplus/LogLevel.h>

#include <QByteArray>
#include <QRegularExpression>

#include <array>
#include <atomic>
#include <functional>
#include <vector>

namespace wplus {

class LogStatistics;

// The log filter: which lines of a log have the chosen levels (and text). Runs on a
// worker thread over a snapshot, block by block, so it works for 10 GB files; can continue
// where it stopped when data was appended (follow mode).
//
// Entries: the lines after an entry's first line that belong to it (stack traces,
// SQL, JSON dumps) are shown when their entry is. How an entry starts:
// - Heuristic: every line, except a line with leading blanks ("  File ...", "\tat ..."),
//   "Caused by: ...", a Python "Traceback" inside an entry and the exception line after it.
// - Timestamp: a line that starts with a time stamp (or with a level, e.g. "ERROR:root:").
//   detectLogEntryStart picks it when the file starts so and many of its first lines do.
// - Pattern: a line where `pattern` matches at its start (the user's rule for the file).
// Blank lines are left out.
enum class LogEntryStart : quint8 { Heuristic, Timestamp, Pattern };

struct LogScanOptions
{
    LogEntryStart entryStart = LogEntryStart::Heuristic;
    QRegularExpression pattern; // Pattern: matched at the line start
    quint8 levels = 0;  // bit 1 << int(LogLevel): the levels shown; LogLevel::None: lines without a level
    QByteArray text;    // shown lines contain it (ASCII case-insensitive); empty: any
    size_t maxHits = 5'000'000;
    // The error statistics: every entry's first line goes there (not the unterminated
    // last line, which comes once it is complete). The caller locks its mutex while scanning.
    LogStatistics *statistics = nullptr;
    static constexpr quint8 bit(LogLevel level) { return quint8(1u << int(level)); }
};

struct LogHit
{
    qint64 offset = 0;   // the line's start
    qint64 line = 0;     // 0-based line number
    LogLevel level = LogLevel::None; // its entry's level
    bool continuation = false;
};

// Where a scan stopped, to continue it.
struct LogScanState
{
    qint64 offset = 0; // the next line's start
    qint64 line = 0;
    bool inEntry = false;
    bool entryMatched = false;
    LogLevel entryLevel = LogLevel::None;
    bool previousContinuation = false;
    std::array<qint64, kLogLevelCount> counts{}; // entries per level (that contain the text)
    bool truncated = false;                       // more than maxHits
};

// Heuristic or Timestamp for a log, from its first bytes (e.g. 64 KB).
WPLUS_CORE_EXPORT LogEntryStart detectLogEntryStart(QByteArrayView head);
// Whether a line begins with a time stamp ("2026-...", "[17-Nov-2026 ...]", "Nov 17 ...").
WPLUS_CORE_EXPORT bool startsWithLogTimestamp(QByteArrayView line);

// Scans the lines that start in [state.offset, limit) and end with a line break; with `final`
// also an unterminated last line, whose hit goes to `pending` (the state does not move past it,
// so a continued scan sees the line again once it is complete). False if cancelled.
WPLUS_CORE_EXPORT bool scanLog(const PieceTable &text, qint64 limit, bool final, const LogScanOptions &options,
                               LogScanState &state, std::vector<LogHit> &hits, std::vector<LogHit> &pending,
                               const std::atomic_bool &cancelled);

} // namespace wplus
