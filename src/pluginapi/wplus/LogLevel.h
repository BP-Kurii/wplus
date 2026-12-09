#pragma once

// Log levels of a log line, header-only and QtCore-only, shared by the Log format
// plugin (highlighting), the log filter and the log statistics of w+. Plugins may use it too.
//
// Only the start of a line is looked at (kLogLevelScan bytes; the status of access logs up to
// kLogAccessScan, as request lines can be long), so
// it costs about the same for every line of a 10 GB file. Recognized, among others:
// - a level word in capitals: "ERROR", "WARNING", "app.ERROR:" (Monolog), "ERROR:root:" and
//   "... - WARNING - ..." (Python logging), "WARNING: [pool www]" (PHP-FPM), "[INFO]" (gunicorn)
// - any case inside brackets: "[error]" and "[core:warn]" (Apache, nginx), "<debug>", "[ERR]" and
//   "[WRN]" (Serilog), "trace1" ... "trace8" (Apache)
// - "level=error", "lvl=warn", "severity=info", "\"level\":\"error\"" (logfmt, JSON logs)
// - PHP: "PHP Fatal error:", "PHP Warning:", "PHP Notice:", "PHP Deprecated:", "PHP Parse error:"
//   and the same at the line start without "PHP" (display_errors)
// - Python: "Traceback (most recent call last):", "ValueError: ..." (an exception at the line
//   start), "x.py:12: DeprecationWarning: ..." (warnings module)
// - .NET console logging: "fail:", "crit:", "warn:", "info:", "dbug:", "trce:" at the line start
// - glog: "E1117 10:00:00.123456 ..." (I, W, E, F and the date)
// - access logs (Apache, nginx, Django, uvicorn): the status after "HTTP/1.1": 5xx is an error,
//   4xx a warning, others info

#include <QByteArrayView>
#include <QtGlobal>

#include <algorithm>

namespace wplus {

enum class LogLevel : quint8 { None, Trace, Debug, Info, Warning, Error };
constexpr int kLogLevelCount = 6; // including None

struct LogLevelMatch
{
    LogLevel level = LogLevel::None;
    qsizetype start = 0; // the level word (or status code) inside the line
    qsizetype length = 0;
};

constexpr qsizetype kLogLevelScan = 256;       // bytes of a line that are looked at
constexpr qsizetype kLogAccessScan = 16384;    // access logs: the request line can be long (servers allow ~8 KB)

namespace logdetail {

inline bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isWordChar(char c) { return isAlpha(c) || isDigit(c) || c == '_'; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

inline bool equalsLower(QByteArrayView word, const char *lowerText)
{
    qsizetype i = 0;
    for (; lowerText[i]; ++i) {
        if (i >= word.size() || lower(word[i]) != lowerText[i])
            return false;
    }
    return i == word.size();
}

// The level of a word. `anyCase`: also lower case and the short forms (inside brackets, after
// "level="); otherwise the word must be in capitals.
inline LogLevel levelOfWord(QByteArrayView word, bool anyCase)
{
    if (word.size() < 3 || word.size() > 11)
        return LogLevel::None;
    switch (lower(word[0])) { // the first letters of the words below: most words end here
    case 'e': case 'f': case 'c': case 'a': case 's': case 'p': case 'w': case 'i': case 'n': case 'd': case 't': case 'v':
        break;
    default:
        return LogLevel::None;
    }
    if (!anyCase) {
        for (const char c : word) {
            if (c < 'A' || c > 'Z')
                return LogLevel::None;
        }
    }
    struct Entry
    {
        const char *text;
        LogLevel level;
        bool shortForm; // only with anyCase
    };
    static constexpr Entry kWords[] = {
        {"error", LogLevel::Error, false},    {"fatal", LogLevel::Error, false},     {"critical", LogLevel::Error, false},
        {"crit", LogLevel::Error, false},     {"emerg", LogLevel::Error, false},     {"emergency", LogLevel::Error, false},
        {"alert", LogLevel::Error, false},    {"severe", LogLevel::Error, false},    {"panic", LogLevel::Error, false},
        {"err", LogLevel::Error, true},       {"ftl", LogLevel::Error, true},        {"fail", LogLevel::Error, true},
        {"warning", LogLevel::Warning, false}, {"warn", LogLevel::Warning, false},   {"wrn", LogLevel::Warning, true},
        {"info", LogLevel::Info, false},      {"notice", LogLevel::Info, false},     {"inf", LogLevel::Info, true},
        {"information", LogLevel::Info, true},
        {"debug", LogLevel::Debug, false},    {"fine", LogLevel::Debug, false},      {"finer", LogLevel::Debug, false},
        {"finest", LogLevel::Debug, false},   {"dbg", LogLevel::Debug, true},        {"dbug", LogLevel::Debug, true},
        {"trace", LogLevel::Trace, false},    {"verbose", LogLevel::Trace, false},   {"vrb", LogLevel::Trace, true},
        {"trce", LogLevel::Trace, true},
    };
    for (const Entry &entry : kWords) {
        if ((anyCase || !entry.shortForm) && equalsLower(word, entry.text))
            return entry.level;
    }
    // Apache: trace1 ... trace8
    if (anyCase && word.size() == 6 && equalsLower(word.first(5), "trace") && word[5] >= '1' && word[5] <= '8')
        return LogLevel::Trace;
    return LogLevel::None;
}

inline bool startsWith(QByteArrayView line, qsizetype at, const char *text)
{
    for (qsizetype i = 0; text[i]; ++i) {
        if (at + i >= line.size() || line[at + i] != text[i])
            return false;
    }
    return true;
}

// A word at `at` (letters, digits, '_'): its end.
inline qsizetype wordEnd(QByteArrayView line, qsizetype at, qsizetype limit)
{
    while (at < limit && isWordChar(line[at]))
        ++at;
    return at;
}

// PHP's messages: "Fatal error:", "Warning:" ... at `at`; the length up to the ':'.
inline LogLevelMatch phpMessage(QByteArrayView line, qsizetype at)
{
    struct Entry
    {
        const char *text;
        LogLevel level;
    };
    static constexpr Entry kMessages[] = {
        {"Fatal error:", LogLevel::Error},           {"Parse error:", LogLevel::Error},
        {"Recoverable fatal error:", LogLevel::Error}, {"Catchable fatal error:", LogLevel::Error},
        {"Warning:", LogLevel::Warning},             {"Notice:", LogLevel::Info},
        {"Deprecated:", LogLevel::Warning},          {"Strict Standards:", LogLevel::Info},
    };
    for (const Entry &entry : kMessages) {
        if (startsWith(line, at, entry.text))
            return {entry.level, at, qsizetype(qstrlen(entry.text)) - 1};
    }
    return {};
}

} // namespace logdetail

// The level of one line (without its line ending).
inline LogLevelMatch detectLogLevel(QByteArrayView line)
{
    using namespace logdetail;
    const qsizetype limit = std::min(line.size(), kLogLevelScan);
    if (limit == 0)
        return {};

    // ---- what only counts at the line start
    if (limit >= 5 && line[4] == ':' && isAlpha(line[0]) && line[0] >= 'a') { // .NET console logging
        const QByteArrayView word = line.first(4);
        if (equalsLower(word, "fail") || equalsLower(word, "crit"))
            return {LogLevel::Error, 0, 4};
        if (equalsLower(word, "warn"))
            return {LogLevel::Warning, 0, 4};
        if (equalsLower(word, "info"))
            return {LogLevel::Info, 0, 4};
        if (equalsLower(word, "dbug"))
            return {LogLevel::Debug, 0, 4};
        if (equalsLower(word, "trce"))
            return {LogLevel::Trace, 0, 4};
    }
    if (limit >= 6 && (line[0] == 'I' || line[0] == 'W' || line[0] == 'E' || line[0] == 'F') && isDigit(line[1])
        && isDigit(line[2]) && isDigit(line[3]) && isDigit(line[4]) && line[5] == ' ') { // glog
        const LogLevel level = line[0] == 'I' ? LogLevel::Info : line[0] == 'W' ? LogLevel::Warning : LogLevel::Error;
        return {level, 0, 1};
    }
    if (startsWith(line, 0, "Traceback (most recent call last):"))
        return {LogLevel::Error, 0, 9};
    if (const LogLevelMatch php = phpMessage(line, 0); php.level != LogLevel::None)
        return php;
    if (isAlpha(line[0])) { // an exception at the line start: "ValueError: ...", "java.io.IOException: ..."
        qsizetype end = 0;
        while (end < limit && (isWordChar(line[end]) || line[end] == '.' || line[end] == '$'))
            ++end;
        const QByteArrayView name = line.first(end);
        if ((end == line.size() || line[end] == ':') && (name.endsWith("Error") || name.endsWith("Exception"))
            && name != "ERROR")
            return {LogLevel::Error, 0, end};
    }

    // ---- the first level word, left to right
    for (qsizetype i = 0; i < limit;) {
        const char c = line[i];
        if (c == '[' || c == '<') { // "[error]", "[core:warn]", "<debug>"
            const char close = c == '[' ? ']' : '>';
            qsizetype end = i + 1;
            while (end < limit && end - i <= 40 && line[end] != close && line[end] != c)
                ++end;
            if (end < limit && line[end] == close) {
                qsizetype wordStart = end;
                while (wordStart > i + 1 && isWordChar(line[wordStart - 1]))
                    --wordStart;
                const bool alone = wordStart == i + 1 || line[wordStart - 1] == ':';
                if (alone) {
                    if (const LogLevel level = levelOfWord(line.sliced(wordStart, end - wordStart), true); level != LogLevel::None)
                        return {level, wordStart, end - wordStart};
                }
            }
            ++i;
            continue;
        }
        if (!isWordChar(c)) {
            ++i;
            continue;
        }
        const qsizetype end = wordEnd(line, i, limit);
        const QByteArrayView word = line.sliced(i, end - i);
        const bool boundary = (i == 0 || !isWordChar(line[i - 1])) && (end == line.size() || !isWordChar(line[end]));
        if (boundary) {
            if (const LogLevel level = levelOfWord(word, false); level != LogLevel::None)
                return {level, i, end - i};
            // level=error, lvl=warn, severity=info, "level":"error"
            const char first = lower(c);
            if ((first == 'l' || first == 's') && (equalsLower(word, "level") || equalsLower(word, "lvl") || equalsLower(word, "severity")
                || equalsLower(word, "loglevel"))) {
                qsizetype v = end;
                if (v < limit && line[v] == '"')
                    ++v;
                if (v < limit && (line[v] == '=' || line[v] == ':')) {
                    ++v;
                    while (v < limit && (line[v] == ' ' || line[v] == '"'))
                        ++v;
                    const qsizetype valueEnd = wordEnd(line, v, limit);
                    if (const LogLevel level = levelOfWord(line.sliced(v, valueEnd - v), true); level != LogLevel::None)
                        return {level, v, valueEnd - v};
                }
            }
            // "PHP Warning:", "PHP Fatal error:"
            if (word == "PHP" && end + 1 < limit && line[end] == ' ') {
                if (const LogLevelMatch php = phpMessage(line, end + 1); php.level != LogLevel::None)
                    return {php.level, i, php.start + php.length - i};
            }
            // Python's warnings module: "x.py:12: DeprecationWarning: ..."
            if (c >= 'A' && c <= 'Z' && word.size() > 7 && word.endsWith("Warning") && end < line.size() && line[end] == ':' && c >= 'A' && c <= 'Z')
                return {LogLevel::Warning, i, end - i};
        }
        i = end;
    }

    // ---- access logs: the status after the request, '"GET / HTTP/1.1" 404 ...'
    const qsizetype accessLimit = std::min(line.size(), kLogAccessScan);
    for (qsizetype at = line.first(accessLimit).indexOf("HTTP/"); at >= 0;
         at = line.first(accessLimit).indexOf("HTTP/", at + 5)) {
        qsizetype s = at + 5;
        while (s < accessLimit && (isDigit(line[s]) || line[s] == '.'))
            ++s;
        if (s < accessLimit && line[s] == '"')
            ++s;
        if (s >= accessLimit || line[s] != ' ')
            continue;
        ++s;
        if (s + 3 > line.size() || !isDigit(line[s]) || !isDigit(line[s + 1]) || !isDigit(line[s + 2])
            || (s + 3 < line.size() && isWordChar(line[s + 3])))
            continue;
        const LogLevel level = line[s] == '5' ? LogLevel::Error : line[s] == '4' ? LogLevel::Warning : LogLevel::Info;
        return {level, s, 3};
    }
    return {};
}

// A time stamp at the start of a line (for its color): "2026-11-17 10:00:00,123",
// "[17-Nov-2026 10:00:00 UTC]" (the part inside the brackets), "Nov 17 10:00:00" (syslog).
// Returns its range; length 0 if there is none.
inline LogLevelMatch detectLogTimestamp(QByteArrayView line)
{
    using namespace logdetail;
    const qsizetype limit = std::min(line.size(), qsizetype(64));
    if (limit < 8)
        return {};
    const auto hasTime = [&](qsizetype from, qsizetype to) {
        int digits = 0;
        bool colon = false;
        for (qsizetype i = from; i < to; ++i) {
            digits += isDigit(line[i]) ? 1 : 0;
            colon = colon || line[i] == ':';
        }
        return colon && digits >= 4;
    };
    if (line[0] == '[') {
        const qsizetype close = line.first(limit).indexOf(']');
        if (close > 1 && hasTime(1, close))
            return {LogLevel::None, 1, close - 1};
        return {};
    }
    qsizetype from = 0;
    static constexpr const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    for (const char *month : kMonths) {
        if (startsWith(line, 0, month) && line[3] == ' ')
            from = 4;
    }
    if (!isDigit(line[from]) && !(from > 0 && line[from] == ' '))
        return {};
    qsizetype end = from;
    while (end < limit) {
        const char c = line[end];
        if (!(isDigit(c) || c == '-' || c == '/' || c == ':' || c == '.' || c == ',' || c == 'T' || c == 'Z' || c == '+' || c == ' '))
            break;
        ++end;
    }
    while (end > from && (line[end - 1] == ' ' || line[end - 1] == '-' || line[end - 1] == ','))
        --end;
    if (end - from < 8 || !hasTime(from, end))
        return {};
    return {LogLevel::None, 0, end};
}

} // namespace wplus
