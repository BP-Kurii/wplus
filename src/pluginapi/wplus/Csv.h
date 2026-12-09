#pragma once

// Separated values (CSV, TSV ...), header-only and QtCore-only: the CSV plugin, the
// editor's column view, sorting by a column and the table view use it. Plugins may too.
// Fields are separated by one character (',' ';' tab '|'); a field in double quotes may hold
// the separator, line breaks and "" for a quote (RFC 4180).

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

#include <algorithm>
#include <array>
#include <vector>

namespace wplus::csv {

struct Field
{
    qsizetype start = 0;  // in the line, including a quote
    qsizetype length = 0;
    bool quoted = false;
};

// The fields of one line. A quote still open at its end (a field with a line break) sets
// `*open`; the last field then runs to the end of the line.
inline std::vector<Field> splitLine(QByteArrayView line, char separator, bool *open = nullptr)
{
    std::vector<Field> fields;
    qsizetype i = 0;
    bool unterminated = false;
    while (true) {
        Field field;
        field.start = i;
        if (i < line.size() && line[i] == '"') {
            field.quoted = true;
            ++i;
            bool closed = false;
            while (i < line.size()) {
                if (line[i] == '"') {
                    if (i + 1 < line.size() && line[i + 1] == '"') {
                        i += 2;
                        continue;
                    }
                    ++i;
                    closed = true;
                    break;
                }
                ++i;
            }
            unterminated = !closed;
            while (i < line.size() && line[i] != separator) // text after the closing quote belongs to the field
                ++i;
        } else {
            while (i < line.size() && line[i] != separator)
                ++i;
        }
        field.length = i - field.start;
        fields.push_back(field);
        if (i >= line.size() || unterminated)
            break;
        ++i; // the separator
    }
    if (open)
        *open = unterminated;
    return fields;
}

// A field's value: without its quotes, "" as ".
inline QByteArray value(QByteArrayView raw)
{
    QByteArrayView text = raw;
    while (!text.isEmpty() && text.back() == '\r')
        text.chop(1);
    if (text.size() < 2 || text.front() != '"')
        return text.trimmed().toByteArray();
    const qsizetype close = text.lastIndexOf('"');
    QByteArray out;
    out.reserve(text.size());
    for (qsizetype i = 1; i < close; ++i) {
        out += text[i];
        if (text[i] == '"' && i + 1 < close && text[i + 1] == '"')
            ++i;
    }
    return out;
}

// A value as a field: quoted if it holds the separator, a quote, a line break or blanks at its ends.
inline QByteArray quote(QByteArrayView value, char separator)
{
    const bool needs = value.contains(separator) || value.contains('"') || value.contains('\n') || value.contains('\r')
                       || (!value.isEmpty() && (value.front() == ' ' || value.back() == ' '));
    if (!needs)
        return value.toByteArray();
    QByteArray out("\"");
    for (const char c : value) {
        out += c;
        if (c == '"')
            out += '"';
    }
    return out + '"';
}

// Where the record starting at `start` ends: the offset of its line break ('\n'; a '\r'
// before it belongs to the break), or the end of the text. Quoted fields may span lines.
inline qsizetype recordEnd(QByteArrayView text, qsizetype start)
{
    bool quoted = false;
    for (qsizetype i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"')
            quoted = !quoted; // "" toggles twice
        else if (c == '\n' && !quoted)
            return i;
    }
    return text.size();
}

// The separator of a text, from its first lines: the candidate that splits most lines into
// the same number of fields (more than one). `suffix` decides first (tsv/tab, psv).
inline char detectSeparator(QByteArrayView head, QStringView suffix = {})
{
    if (suffix.compare(QLatin1String("tsv"), Qt::CaseInsensitive) == 0 || suffix.compare(QLatin1String("tab"), Qt::CaseInsensitive) == 0)
        return '\t';
    if (suffix.compare(QLatin1String("psv"), Qt::CaseInsensitive) == 0)
        return '|';
    static constexpr std::array<char, 4> candidates{',', ';', '\t', '|'};
    char best = ',';
    double bestScore = 0;
    for (const char candidate : candidates) {
        std::vector<int> counts;
        for (qsizetype start = 0; start < head.size() && counts.size() < 50;) {
            const qsizetype end = recordEnd(head, start);
            if (end >= head.size() && start > 0)
                break; // the last line may be cut
            const QByteArrayView line = head.sliced(start, end - start);
            if (!line.trimmed().isEmpty())
                counts.push_back(int(splitLine(line, candidate).size()));
            start = end + 1;
        }
        if (counts.empty())
            continue;
        // How many lines have the most frequent field count, and is it more than one field?
        std::vector<int> sorted = counts;
        std::sort(sorted.begin(), sorted.end());
        int mode = sorted.front();
        int modeCount = 0;
        for (size_t i = 0; i < sorted.size();) {
            size_t j = i;
            while (j < sorted.size() && sorted[j] == sorted[i])
                ++j;
            if (int(j - i) > modeCount) {
                modeCount = int(j - i);
                mode = sorted[i];
            }
            i = j;
        }
        if (mode < 2)
            continue;
        const double score = double(modeCount) / double(counts.size()) * 100 + std::min(mode, 50);
        if (score > bestScore) {
            bestScore = score;
            best = candidate;
        }
    }
    return best;
}

enum class CellKind { Empty, Number, Date, Text };

namespace detail {

// Without blanks, a sign of a currency or % around it.
inline QByteArrayView numberCore(QByteArrayView v)
{
    const auto strip = [&](bool front) {
        while (!v.isEmpty()) {
            const QByteArrayView end = front ? v.first(std::min<qsizetype>(3, v.size())) : v.last(std::min<qsizetype>(3, v.size()));
            if ((front ? v.front() : v.back()) == ' ' || (front ? v.front() : v.back()) == '%' || (front ? v.front() : v.back()) == '$') {
                v = front ? v.sliced(1) : v.chopped(1);
            } else if (front ? end.startsWith("\xE2\x82\xAC") : end.endsWith("\xE2\x82\xAC")) { // €
                v = front ? v.sliced(3) : v.chopped(3);
            } else if (front ? v.startsWith("\xC2\xA3") : v.endsWith("\xC2\xA3")) { // £
                v = front ? v.sliced(2) : v.chopped(2);
            } else {
                break;
            }
        }
    };
    strip(true);
    strip(false);
    return v;
}

} // namespace detail

// "12", "-3.5", "1,234.50", "1.234,50", "12 %", "€ 5", "1e9" are numbers; "2026-11-18",
// "18.11.2026", "11/18/2026" (maybe with a time after them) are dates.
inline CellKind kindOf(QByteArrayView value)
{
    const QByteArrayView v = value.trimmed();
    if (v.isEmpty())
        return CellKind::Empty;
    const auto digit = [&](qsizetype i) { return i < v.size() && v[i] >= '0' && v[i] <= '9'; };
    if (v.size() >= 10 && digit(0) && digit(1)
        && ((digit(2) && digit(3) && v[4] == '-' && digit(5) && digit(6) && v[7] == '-' && digit(8) && digit(9))
            || ((v[2] == '.' || v[2] == '/') && digit(3) && digit(4) && v[5] == v[2] && digit(6) && digit(7) && digit(8) && digit(9))))
        return CellKind::Date;
    const QByteArrayView core = detail::numberCore(v);
    qsizetype i = 0;
    if (i < core.size() && (core[i] == '-' || core[i] == '+'))
        ++i;
    int digits = 0;
    while (i < core.size() && ((core[i] >= '0' && core[i] <= '9') || core[i] == '.' || core[i] == ',' || core[i] == '\'')) {
        digits += core[i] >= '0' && core[i] <= '9' ? 1 : 0;
        ++i;
    }
    if (digits > 0 && i < core.size() && (core[i] == 'e' || core[i] == 'E')) { // exponent
        ++i;
        if (i < core.size() && (core[i] == '-' || core[i] == '+'))
            ++i;
        const qsizetype exponent = i;
        while (i < core.size() && core[i] >= '0' && core[i] <= '9')
            ++i;
        if (i == exponent)
            return CellKind::Text;
    }
    return digits > 0 && i == core.size() ? CellKind::Number : CellKind::Text;
}

// The number of a number cell, for sorting. The decimal mark is the later of '.' and ','
// when both occur ("1.234,50", "1,234.50"); a single ',' with other than three digits after
// it is one too ("3,5"); other marks group thousands.
inline double numberOf(QByteArrayView value)
{
    const QByteArrayView v = detail::numberCore(value.trimmed());
    const qsizetype dot = v.lastIndexOf('.');
    const qsizetype comma = v.lastIndexOf(',');
    char decimal = '.';
    if (dot >= 0 && comma >= 0)
        decimal = comma > dot ? ',' : '.';
    else if (comma >= 0 && v.count(',') == 1 && v.size() - comma - 1 != 3)
        decimal = ',';
    QByteArray digits;
    for (const char c : v) {
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == 'e' || c == 'E')
            digits += c;
        else if (c == decimal)
            digits += '.';
    }
    bool ok = false;
    const double number = digits.toDouble(&ok);
    return ok ? number : 0;
}

// Does the first of the sample rows look like a header? Its fields are text (not numbers or
// dates), not empty, all different; and a column below is mostly numbers or dates, or none
// of its names comes again in its column.
inline bool looksLikeHeader(const std::vector<std::vector<QByteArray>> &rows)
{
    if (rows.size() < 2 || rows.front().size() < 1)
        return false;
    const std::vector<QByteArray> &first = rows.front();
    for (size_t c = 0; c < first.size(); ++c) {
        if (kindOf(first[c]) != CellKind::Text)
            return false;
        for (size_t d = 0; d < c; ++d)
            if (first[c].compare(first[d], Qt::CaseInsensitive) == 0)
                return false;
    }
    bool typedColumn = false;
    bool repeated = false;
    for (size_t c = 0; c < first.size(); ++c) {
        int typed = 0;
        int filled = 0;
        for (size_t r = 1; r < rows.size(); ++r) {
            if (c >= rows[r].size())
                continue;
            const CellKind kind = kindOf(rows[r][c]);
            filled += kind != CellKind::Empty ? 1 : 0;
            typed += kind == CellKind::Number || kind == CellKind::Date ? 1 : 0;
            repeated = repeated || rows[r][c] == first[c];
        }
        typedColumn = typedColumn || (filled > 0 && typed * 10 >= filled * 6);
    }
    return typedColumn || !repeated;
}

} // namespace wplus::csv
