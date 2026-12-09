#pragma once

#include "core/wplus_core_export.h"

#include "Encoding.h"

#include <QByteArray>
#include <QRegularExpression>
#include <QString>
#include <QByteArrayView>
#include <QStringList>

#include <array>
#include <vector>

#include <functional>
#include <optional>

namespace wplus {

struct SearchQuery
{
    // Hex: a byte sequence such as "FF D8 ?? E0" (?? matches any byte).
    // Structure: a JSONPath or XPath on the document's structure tree; no text
    // pattern, SearchPattern::compile refuses it and SearchController runs StructureQuery.
    enum class Mode { Normal, Extended, Regex, Hex, Structure };
    QString pattern;
    Mode mode = Mode::Normal;
    bool matchCase = false;
    bool wholeWord = false;

    bool operator==(const SearchQuery &) const = default;
};

// Converts the escapes of the "extended" search mode into bytes:
// \n \r \t \0 (NUL) \s (space) \\ \xHH (any byte) \uHHHH (a code point).
// Other characters and \u are encoded in `encoding`.
WPLUS_CORE_EXPORT std::optional<QByteArray> unescapeExtended(const QString &text, QString *error = nullptr,
                                           Encoding encoding = Encoding::Utf8);

// Parses a hex byte sequence ("4A 50 ?? FF", spaces optional): its bytes and per byte a mask
// of the bits that must match (0xFF a fixed byte, 0x00 a wildcard). Wildcards like the
// signature tools write them: "??" or a lone "?" (IDA, x64dbg: "48 8B ? ? E8") for a byte,
// "4?" or "?8" for one hex digit. nullopt (and `error`) if it is not one.
struct HexPattern
{
    QByteArray bytes; // the known bits, the others 0
    QByteArray masks; // per byte
};
WPLUS_CORE_EXPORT std::optional<HexPattern> parseHexPattern(const QString &text, QString *error = nullptr);

// A compiled search query.
//
// Normal and extended queries become a byte search (with ASCII case folding
// when case is ignored), which also finds bytes that are not valid UTF-8.
// A normal query with non-ASCII letters and "ignore case" uses a regular
// expression instead, so "ä" also finds "Ä". Regular expressions match within
// one line; only literal (normal/extended) patterns can contain line breaks.
class WPLUS_CORE_EXPORT SearchPattern
{
public:
    // `encoding` is the encoding of the text that will be searched (a byte-compatible one).
    static std::optional<SearchPattern> compile(const SearchQuery &query, QString *error = nullptr,
                                                Encoding encoding = Encoding::Utf8);

    const SearchQuery &query() const { return m_query; }
    Encoding encoding() const { return m_encoding; }
    // True for literal patterns that contain \n or \r; they are searched across lines.
    bool spansLines() const { return m_spansLines; }
    qsizetype literalLength() const { return m_literal.size(); }

    struct LineMatch
    {
        qsizetype start = 0;  // byte offset in the line
        qsizetype length = 0; // in bytes
        QStringList captures; // regular expressions only: $0, $1, ...
    };
    // Calls `onMatch` for every non-empty match in one line (without its line
    // ending), in order. Stops and returns false when `onMatch` returns false.
    bool matchLine(QByteArrayView line, const std::function<bool(const LineMatch &)> &onMatch) const;

    // Literal patterns only: index of the next match in `bytes` at or after `from`, or -1.
    // Whole-word checks look at the neighbouring bytes inside `bytes`.
    qsizetype indexIn(QByteArrayView bytes, qsizetype from) const;
    // True for byte patterns (normal and extended mode, not regular expressions).
    bool isLiteral() const { return !m_useRegex; }

    // The bytes that replace a match: literal text (normal), unescaped text
    // (extended), or the template with $1 / \1 / ${name} expanded (regex).
    QByteArray replacement(const QString &replaceWith, const QStringList &captures) const;

private:
    SearchQuery m_query;
    Encoding m_encoding = Encoding::Utf8;
    bool m_useRegex = false;
    bool m_spansLines = false;
    // Literal patterns: Boyer-Moore-Horspool over bytes mapped through m_fold
    // (ASCII lowercase when case is ignored), so no lowered copy of the text is needed.
    qsizetype find(QByteArrayView haystack, qsizetype from) const;
    void prepareSearcher();

    QByteArray m_literal; // ASCII-lowercased when case is ignored
    QByteArray m_masks; // hex mode: per byte of m_literal, the bits that must match (empty: all)
    std::array<quint8, 256> m_fold{};
    std::array<qsizetype, 256> m_skip{};
    QRegularExpression m_regex;
};

} // namespace wplus
