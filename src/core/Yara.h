#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace wplus::Yara {

// YARA rules: our own subset of the language, no library. Rules are compiled from
// their source text; problems carry the line and the byte range in that text, so the editor
// can mark them (DocumentStructure for the "yara" language) and the YARA panel can list them.
//
// Supported: rules with tags, meta, private/global; text strings with nocase, wide, ascii,
// fullword, private, xor (also ranges), base64/base64wide (also with an own alphabet); hex
// strings with wildcards, nibbles, ~ (not), jumps [n-m] and alternatives; regular expressions
// (QRegularExpression, i/s flags, nocase, wide, ascii, fullword); conditions with and/or/not,
// comparisons, arithmetic, bit operations, #a, @a[i], !a[i], $a at/in, filesize, entrypoint,
// (u)int8/16/32(be), "N of" strings/rules (also at/in, percentages), for-of, for-in loops,
// defined, string operators (contains, matches, ...); the modules math, hash and part of pe.
// Matches are at most kMaxMatchLength bytes long; each string keeps at most kMaxMatches.

struct Problem
{
    int line = 0;       // 1-based
    qint64 offset = 0;  // byte offset in the source
    qint64 length = 0;
    QString message;
    bool warning = false;
};

struct Rules; // compiled, immutable

constexpr qint64 kMaxMatchLength = 4096;
constexpr int kMaxMatches = 100000;

struct WPLUS_CORE_EXPORT CompileResult
{
    std::shared_ptr<const Rules> rules; // the rules without errors (never null)
    QList<Problem> problems;            // sorted by offset
    int ruleCount = 0;                  // rules in the source, also those with errors
    int runnable = 0;                   // rules without errors
    bool hasErrors() const;
};

// `include "file"`: returns the file's text or nothing (then `error` says why); without a
// callback includes are errors.
using IncludeReader = std::function<std::optional<QByteArray>(const QString &name, QString *error)>;
WPLUS_CORE_EXPORT CompileResult compile(const QByteArray &source, const IncludeReader &include = {});
// Includes relative to `directory` (the rules file's folder) read from the disk.
WPLUS_CORE_EXPORT IncludeReader includeFromDirectory(const QString &directory);

struct Match
{
    qint64 offset = 0;
    qint64 length = 0;
};

struct StringResult
{
    QString id;           // "$a"
    QList<Match> matches; // rising offsets
    bool truncated = false;
};

struct RuleResult
{
    QString name;
    QStringList tags;
    QList<QPair<QString, QString>> meta; // values as written ("text" without the quotes)
    int line = 0;                        // in the rules' source
    bool matched = false;
    QList<StringResult> strings;         // not the private ones
};

struct ScanResult
{
    QList<RuleResult> rules; // in source order, not the private ones
    QList<Problem> problems; // e.g. too many matches
    bool cancelled = false;
};

// `read(position, length)` returns the data's bytes there (fewer at its end).
using Reader = std::function<QByteArray(qint64, qint64)>;
WPLUS_CORE_EXPORT ScanResult scan(const Rules &rules, const Reader &read, qint64 size,
                                  const std::atomic_bool *cancelled = nullptr,
                                  const std::function<void(int percent)> &progress = {});

} // namespace wplus::Yara
