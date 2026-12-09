#include "LogScan.h"

#include "LogStatistics.h"

#include <algorithm>
#include <cstring>

namespace wplus {

namespace {

constexpr qint64 kChunk = 4 * 1024 * 1024;
constexpr qsizetype kTextScan = 4096; // the text filter looks at this much of a line

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
}

bool containsText(QByteArrayView line, const QByteArray &loweredText)
{
    if (loweredText.isEmpty())
        return true;
    const QByteArrayView head = line.first(std::min(line.size(), kTextScan));
    const auto it = std::search(head.begin(), head.end(), loweredText.begin(), loweredText.end(),
                                [](char a, char b) { return lower(a) == b; });
    return it != head.end();
}

// "ValueError: x", "java.io.IOException: x" (the level word is the whole name at the line start).
bool isExceptionLine(QByteArrayView line, const LogLevelMatch &match)
{
    if (match.level != LogLevel::Error || match.start != 0)
        return false;
    const QByteArrayView name = line.first(match.length);
    return name.endsWith("Error") || name.endsWith("Exception");
}

bool isTraceback(QByteArrayView line)
{
    return line.startsWith("Traceback (most recent call last):");
}

bool matchesAtStart(const QRegularExpression &pattern, QByteArrayView line)
{
    const QString text = QString::fromUtf8(line.first(std::min<qsizetype>(line.size(), 1024)));
    return pattern.match(text, 0, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption).hasMatch();
}

struct Scanner
{
    const LogScanOptions &options;
    LogScanState &state;
    QByteArray loweredText;
    bool record = true; // into the statistics

    // One line (without its line ending); returns whether it is shown, and how.
    bool line(QByteArrayView bytes, LogHit &hit)
    {
        if (bytes.endsWith('\r'))
            bytes.chop(1);
        if (bytes.trimmed().isEmpty())
            return false; // blank lines: neither an entry nor shown
        const LogLevelMatch match = detectLogLevel(bytes);
        const char first = bytes.front();
        const bool blankStart = first == ' ' || first == '\t';
        bool continuation = false;
        if (state.inEntry && options.entryStart == LogEntryStart::Pattern) {
            continuation = !matchesAtStart(options.pattern, bytes);
        } else if (state.inEntry && options.entryStart == LogEntryStart::Timestamp) {
            const bool levelFirst = match.level != LogLevel::None && match.start == 0 && !isTraceback(bytes)
                                    && !isExceptionLine(bytes, match);
            continuation = !startsWithLogTimestamp(bytes) && !levelFirst;
        } else if (state.inEntry) {
            if (match.level == LogLevel::None)
                continuation = blankStart || bytes.startsWith("Caused by:") || bytes.startsWith("...");
            else if (isTraceback(bytes))
                continuation = true;
            else if (state.previousContinuation && isExceptionLine(bytes, match))
                continuation = true;
            else if (blankStart && match.level != LogLevel::None && match.start > 0)
                continuation = true; // an indented line of a stack trace that mentions a level
        }
        state.previousContinuation = continuation;
        if (continuation) {
            hit.level = state.entryLevel;
            hit.continuation = true;
            return state.entryMatched;
        }
        state.inEntry = true;
        state.entryLevel = match.level;
        if (options.statistics && record)
            options.statistics->add(bytes, match.level, hit.offset, hit.line);
        const bool text = containsText(bytes, loweredText);
        if (text)
            ++state.counts[size_t(match.level)];
        state.entryMatched = text && (options.levels & LogScanOptions::bit(match.level));
        hit.level = match.level;
        hit.continuation = false;
        return state.entryMatched;
    }
};

} // namespace

bool startsWithLogTimestamp(QByteArrayView line)
{
    const LogLevelMatch stamp = detectLogTimestamp(line);
    return stamp.length > 0 && stamp.start <= 1;
}

LogEntryStart detectLogEntryStart(QByteArrayView head)
{
    int lines = 0;
    int stamped = 0;
    bool firstStamped = false;
    for (qsizetype start = 0; start < head.size() && lines < 200;) {
        qsizetype end = head.indexOf('\n', start);
        if (end < 0)
            break; // the last line may be cut
        const QByteArrayView line = head.sliced(start, end - start);
        start = end + 1;
        if (line.trimmed().isEmpty() || line.front() == ' ' || line.front() == '\t')
            continue;
        const bool stamp = startsWithLogTimestamp(line);
        firstStamped = firstStamped || (lines == 0 && stamp);
        ++lines;
        stamped += stamp ? 1 : 0;
    }
    // The log starts with a time stamp and many lines do: the others are parts of entries (SQL,
    // JSON dumps, traces), which can be many lines each.
    return firstStamped && stamped >= 2 && stamped * 10 >= lines * 3 ? LogEntryStart::Timestamp : LogEntryStart::Heuristic;
}

bool scanLog(const PieceTable &text, qint64 limit, bool final, const LogScanOptions &options, LogScanState &state,
             std::vector<LogHit> &hits, std::vector<LogHit> &pending, const std::atomic_bool &cancelled)
{
    pending.clear();
    Scanner scanner{options, state, options.text.toLower()};
    const qint64 size = text.size();
    limit = std::min(limit, size);
    const auto add = [&](std::vector<LogHit> &into, const LogHit &hit) {
        if (&into == &hits && hits.size() >= options.maxHits) {
            state.truncated = true;
            return;
        }
        into.push_back(hit);
    };
    while (state.offset < limit) {
        if (cancelled.load(std::memory_order_relaxed))
            return false;
        const QByteArray chunk = text.read(state.offset, std::min(kChunk, size - state.offset));
        if (chunk.isEmpty())
            break;
        qsizetype at = 0;
        bool progressed = false;
        while (at < chunk.size() && state.offset + at < limit) {
            const char *start = chunk.constData() + at;
            const void *newline = std::memchr(start, '\n', size_t(chunk.size() - at));
            if (!newline)
                break;
            const qsizetype length = static_cast<const char *>(newline) - start;
            LogHit hit;
            hit.offset = state.offset + at;
            hit.line = state.line;
            if (scanner.line(QByteArrayView(start, length), hit))
                add(hits, hit);
            ++state.line;
            at += length + 1;
            progressed = true;
        }
        if (progressed) {
            state.offset += at;
            continue;
        }
        // No line break in the rest of the chunk.
        if (state.offset + chunk.size() < size) {
            if (at > 0 || chunk.size() < kChunk) {
                state.offset += at; // read again from the line's start
                continue;
            }
            // A line longer than a chunk: find its end, then look at its start.
            LogHit hit;
            hit.offset = state.offset;
            hit.line = state.line;
            qint64 end = state.offset + chunk.size();
            qint64 newline = -1;
            while (end < size && newline < 0) {
                if (cancelled.load(std::memory_order_relaxed))
                    return false;
                const QByteArray more = text.read(end, std::min(kChunk, size - end));
                if (const qsizetype i = more.indexOf('\n'); i >= 0)
                    newline = end + i;
                end += more.size();
            }
            const QByteArrayView head = QByteArrayView(chunk).first(std::max(kLogAccessScan, kTextScan));
            if (newline < 0) { // the unterminated last line: seen, counted by the next scan
                if (final) {
                    const LogScanState saved = state;
                    scanner.record = false;
                    if (scanner.line(head, hit))
                        add(pending, hit);
                    scanner.record = true;
                    state = saved;
                }
                return true;
            }
            if (scanner.line(head, hit))
                add(hits, hit);
            ++state.line;
            state.offset = newline + 1;
            continue;
        }
        // The unterminated last line of the text: seen, but the state stays before it.
        if (final && at < chunk.size()) {
            LogScanState saved = state;
            LogHit hit;
            hit.offset = state.offset + at;
            hit.line = state.line;
            scanner.record = false;
            if (scanner.line(QByteArrayView(chunk).sliced(at), hit))
                add(pending, hit);
            scanner.record = true;
            state = saved;
            state.offset += at;
        } else {
            state.offset += at;
        }
        return true;
    }
    return true;
}

} // namespace wplus
