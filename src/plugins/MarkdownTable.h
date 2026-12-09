#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <optional>

// Markdown tables from the Format toolbar: a new empty table, and lines of text
// turned into a table, by delimiters found automatically or by the user's pattern.
namespace wplus::markdown {

struct NewTable
{
    int rows = 3;      // body rows
    int columns = 3;
    bool headerRow = true;     // "Column 1", ... (without it the header row stays empty)
    bool headerColumn = false; // the first column in bold ("**Row 1**")
};

// A new table with lines ending in `lineEnding` (no ending after the last). `cellStart` and
// `cellEnd` (may be nullptr) get the first cell's text, to be typed over.
QByteArray newTable(const NewTable &table, QByteArrayView lineEnding, qsizetype *cellStart = nullptr,
                    qsizetype *cellEnd = nullptr);

enum class Choice { Automatic, Yes, No };

struct TableOptions
{
    Choice header = Choice::Automatic;    // the first line is the header row
    Choice boldFirst = Choice::Automatic; // the first column in bold (identifiers)
    // Empty: delimiters found automatically (tab, ";", "|", ",", ":" after a key, runs of
    // spaces, or mixed: "key: a, b, c"). Otherwise a simple pattern: {Name} is a column
    // ("Name" its header), {**Name} a column in bold, {} a column without a name, {-} text
    // left out, * any text, spaces any white space; the rest is matched as written.
    QString pattern;
    bool regex = false; // `pattern` is a regular expression; its groups are the columns
};

// The lines of `text` (whole lines; '\r' before '\n' is ignored; blank lines are left out) as
// a Markdown table. Lines that do not match a pattern become a row with the whole line in its
// first column. nullopt: no line with text, or the pattern is wrong (`error` says why).
std::optional<QByteArray> linesToTable(QByteArrayView text, const TableOptions &options, QByteArrayView lineEnding,
                                       QString *error = nullptr);

// The choice of a form value ("auto", "yes", "no").
Choice choiceFrom(const QString &value);

} // namespace wplus::markdown
