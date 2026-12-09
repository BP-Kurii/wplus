#include "MarkdownTable.h"

#include <QCoreApplication>
#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <map>
#include <vector>

namespace wplus::markdown {

namespace {

enum class Align { None, Left, Center, Right };

struct Table
{
    QStringList header;          // empty: an empty header row
    std::vector<QStringList> rows;
    std::vector<Align> aligns;   // from an existing delimiter row (may be shorter)
    bool boldFirst = false;
};

// Text in the document's bytes: UTF-8 when it is valid UTF-8, otherwise one byte per character,
// so single-byte code pages come back unchanged.
struct Codec
{
    bool utf8 = true;
    QString decode(QByteArrayView bytes) const
    {
        return utf8 ? QString::fromUtf8(bytes) : QString::fromLatin1(bytes);
    }
    QByteArray encode(const QString &text) const { return utf8 ? text.toUtf8() : text.toLatin1(); }
};

Codec codecFor(QByteArrayView bytes)
{
    Codec codec;
    codec.utf8 = QString::fromUtf8(bytes).toUtf8() == bytes;
    return codec;
}

bool isNumber(const QString &cell)
{
    // 42, -1.5, 1,5, 12 345, 1'000, 3.5%
    static const QRegularExpression number(QStringLiteral("^[-+]?\\d+(?:[.,' ]\\d{3})*(?:[.,]\\d+)?%?$"));
    return number.match(cell).hasMatch();
}

bool startsWithNumber(const QString &cell)
{
    const qsizetype first = cell.startsWith(QLatin1Char('-')) || cell.startsWith(QLatin1Char('+')) ? 1 : 0;
    return cell.size() > first && cell.at(first).isDigit();
}

// "|" inside a cell would end it.
QString escapeCell(const QString &cell)
{
    QString result;
    result.reserve(cell.size());
    for (qsizetype i = 0; i < cell.size(); ++i) {
        if (cell.at(i) == QLatin1Char('|') && (i == 0 || cell.at(i - 1) != QLatin1Char('\\')))
            result += QLatin1Char('\\');
        result += cell.at(i);
    }
    return result;
}

// A CSV value in quotes loses them ("a ""b""" -> a "b").
QString unquote(const QString &cell)
{
    if (cell.size() >= 2 && cell.startsWith(QLatin1Char('"')) && cell.endsWith(QLatin1Char('"')))
        return cell.mid(1, cell.size() - 2).replace(QStringLiteral("\"\""), QStringLiteral("\""));
    return cell;
}

QString bold(const QString &cell)
{
    if (cell.isEmpty() || (cell.startsWith(QStringLiteral("**")) && cell.endsWith(QStringLiteral("**")) && cell.size() > 4))
        return cell;
    return QStringLiteral("**") + cell + QStringLiteral("**");
}

QByteArray render(const Table &table, const Codec &codec, QByteArrayView lineEnding)
{
    qsizetype columns = table.header.size();
    for (const QStringList &row : table.rows)
        columns = std::max(columns, row.size());
    columns = std::max<qsizetype>(columns, 1);

    std::vector<QStringList> rows;
    rows.reserve(table.rows.size());
    for (QStringList row : table.rows) {
        for (QString &cell : row)
            cell = escapeCell(cell);
        if (table.boldFirst && !row.isEmpty())
            row[0] = bold(row[0]);
        while (row.size() < columns)
            row << QString();
        rows.push_back(row);
    }
    QStringList header = table.header;
    for (QString &cell : header)
        cell = escapeCell(cell);
    while (header.size() < columns)
        header << QString();

    std::vector<Align> aligns(size_t(columns), Align::None);
    for (qsizetype column = 0; column < columns; ++column) {
        if (size_t(column) < table.aligns.size() && table.aligns[size_t(column)] != Align::None) {
            aligns[size_t(column)] = table.aligns[size_t(column)];
            continue;
        }
        bool any = false;
        bool numbers = true;
        for (const QStringList &row : rows) {
            if (row[column].isEmpty())
                continue;
            any = true;
            numbers = numbers && isNumber(row[column]);
        }
        if (any && numbers)
            aligns[size_t(column)] = Align::Right;
    }

    std::vector<qsizetype> widths(size_t(columns), 3);
    for (qsizetype column = 0; column < columns; ++column) {
        widths[size_t(column)] = std::max(widths[size_t(column)], header[column].size());
        for (const QStringList &row : rows)
            widths[size_t(column)] = std::max(widths[size_t(column)], row[column].size());
    }

    const auto line = [&](const QStringList &cells) {
        QString text = QStringLiteral("|");
        for (qsizetype column = 0; column < columns; ++column) {
            const qsizetype width = widths[size_t(column)];
            const QString &cell = cells[column];
            text += QLatin1Char(' ');
            text += aligns[size_t(column)] == Align::Right ? cell.rightJustified(width) : cell.leftJustified(width);
            text += QStringLiteral(" |");
        }
        return text;
    };
    QString delimiter = QStringLiteral("|");
    for (qsizetype column = 0; column < columns; ++column) {
        const qsizetype width = widths[size_t(column)];
        switch (aligns[size_t(column)]) {
        case Align::Left:
            delimiter += QStringLiteral(" :") + QString(width - 1, QLatin1Char('-'));
            break;
        case Align::Center:
            delimiter += QStringLiteral(" :") + QString(width - 2, QLatin1Char('-')) + QLatin1Char(':');
            break;
        case Align::Right:
            delimiter += QLatin1Char(' ') + QString(width - 1, QLatin1Char('-')) + QLatin1Char(':');
            break;
        case Align::None:
            delimiter += QLatin1Char(' ') + QString(width, QLatin1Char('-'));
            break;
        }
        delimiter += QStringLiteral(" |");
    }

    QByteArray result = codec.encode(line(header));
    result += lineEnding;
    result += codec.encode(delimiter);
    for (const QStringList &row : rows) {
        result += lineEnding;
        result += codec.encode(line(row));
    }
    return result;
}

// ---- delimiters found automatically

bool isPipeRow(const QString &line)
{
    return line.startsWith(QLatin1Char('|'));
}

QStringList splitPipes(QString line)
{
    if (line.startsWith(QLatin1Char('|')))
        line.remove(0, 1);
    if (line.endsWith(QLatin1Char('|')) && !line.endsWith(QStringLiteral("\\|")))
        line.chop(1);
    QStringList cells;
    qsizetype start = 0;
    for (qsizetype i = 0; i < line.size(); ++i) {
        if (line.at(i) == QLatin1Char('|') && (i == 0 || line.at(i - 1) != QLatin1Char('\\'))) {
            cells << line.mid(start, i - start).trimmed();
            start = i + 1;
        }
    }
    cells << line.mid(start).trimmed();
    return cells;
}

std::optional<std::vector<Align>> delimiterRow(const QStringList &cells)
{
    static const QRegularExpression dashes(QStringLiteral("^:?-+:?$"));
    std::vector<Align> aligns;
    for (const QString &cell : cells) {
        if (!dashes.match(cell).hasMatch())
            return std::nullopt;
        const bool left = cell.startsWith(QLatin1Char(':'));
        const bool right = cell.endsWith(QLatin1Char(':'));
        aligns.push_back(left && right ? Align::Center : right ? Align::Right : left ? Align::Left : Align::None);
    }
    return aligns;
}

// Where a delimiter is (outside double quotes); ':' only before white space or the end, so
// times, drive letters and URLs stay whole; ' ' stands for a run of two or more spaces.
struct Cut
{
    qsizetype position;
    qsizetype length;
    QChar kind;
};

std::vector<Cut> cutsOf(const QString &line)
{
    std::vector<Cut> cuts;
    bool quoted = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
            continue;
        }
        if (quoted)
            continue;
        if (c == QLatin1Char('\t') || c == QLatin1Char(';') || c == QLatin1Char(',') || c == QLatin1Char('|')) {
            cuts.push_back({i, 1, c});
        } else if (c == QLatin1Char(':')) {
            if (i + 1 == line.size() || line.at(i + 1) == QLatin1Char(' ') || line.at(i + 1) == QLatin1Char('\t'))
                cuts.push_back({i, 1, c});
        } else if (c == QLatin1Char(' ') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char(' ')) {
            qsizetype end = i;
            while (end < line.size() && line.at(end) == QLatin1Char(' '))
                ++end;
            cuts.push_back({i, end - i, QLatin1Char(' ')});
            i = end - 1;
        }
    }
    return cuts;
}

// A delimiter is part of the structure when most lines have it equally often (at least once).
bool structural(const std::vector<std::vector<Cut>> &cuts, QChar kind, int *count = nullptr)
{
    std::map<int, int> counts;
    for (const std::vector<Cut> &line : cuts)
        ++counts[int(std::count_if(line.begin(), line.end(), [kind](const Cut &cut) { return cut.kind == kind; }))];
    int best = 0;
    int lines = 0;
    for (const auto &[n, howMany] : counts) {
        if (howMany > lines || (howMany == lines && n > best)) {
            best = n;
            lines = howMany;
        }
    }
    if (count)
        *count = best;
    return best > 0 && lines * 10 >= int(cuts.size()) * 6;
}

Table automaticTable(const QStringList &lines, const TableOptions &options)
{
    Table table;
    // An existing table (each line starts with "|"): its cells, its header and alignment.
    if (std::all_of(lines.begin(), lines.end(), isPipeRow)) {
        std::vector<QStringList> rows;
        for (const QString &line : lines)
            rows.push_back(splitPipes(line));
        if (rows.size() >= 2) {
            if (auto aligns = delimiterRow(rows[1])) {
                table.aligns = *aligns;
                table.header = rows[0];
                rows.erase(rows.begin(), rows.begin() + 2);
                table.rows = rows;
                table.boldFirst = options.boldFirst == Choice::Yes;
                if (options.header == Choice::No) {
                    table.rows.insert(table.rows.begin(), table.header);
                    table.header.clear();
                }
                return table;
            }
        }
        table.rows = rows;
    } else {
        std::vector<std::vector<Cut>> cuts;
        cuts.reserve(size_t(lines.size()));
        for (const QString &line : lines)
            cuts.push_back(cutsOf(line));
        // One main delimiter (the first that is structural), and ':' after a key in front of
        // it ("key: a, b, c"); a tab wins over everything (TSV text holds commas).
        QChar primary;
        for (const QChar kind : {QChar(u'\t'), QChar(u';'), QChar(u'|'), QChar(u',')}) {
            if (structural(cuts, kind)) {
                primary = kind;
                break;
            }
        }
        int colons = 0;
        const bool colon = structural(cuts, QLatin1Char(':'), &colons);
        bool keyColon = false;
        if (!primary.isNull() && colon && primary != QLatin1Char('\t')) {
            // The key's ':' comes before the first main delimiter in most lines.
            int before = 0;
            for (const std::vector<Cut> &line : cuts) {
                const auto first = std::find_if(line.begin(), line.end(), [](const Cut &cut) { return cut.kind == QLatin1Char(':'); });
                const auto main = std::find_if(line.begin(), line.end(), [primary](const Cut &cut) { return cut.kind == primary; });
                if (first != line.end() && (main == line.end() || first->position < main->position))
                    ++before;
            }
            keyColon = before * 10 >= int(cuts.size()) * 6;
        } else if (primary.isNull() && colon) {
            primary = QLatin1Char(':');
            keyColon = colons == 1;
        }
        if (primary.isNull() && structural(cuts, QLatin1Char(' ')))
            primary = QLatin1Char(' ');

        for (qsizetype index = 0; index < lines.size(); ++index) {
            const QString &line = lines[index];
            QStringList cells;
            qsizetype start = 0;
            bool keyDone = !keyColon || primary == QLatin1Char(':');
            for (const Cut &cut : cuts[size_t(index)]) {
                bool split = cut.kind == primary && !primary.isNull();
                if (!keyDone && cut.kind == QLatin1Char(':')) {
                    split = true;
                    keyDone = true;
                } else if (cut.kind == primary) {
                    keyDone = true; // no key before the main delimiter in this line
                }
                if (!split)
                    continue;
                cells << line.mid(start, cut.position - start).trimmed();
                start = cut.position + cut.length;
            }
            cells << line.mid(start).trimmed();
            for (QString &cell : cells)
                cell = unquote(cell);
            table.rows.push_back(cells);
        }
        table.boldFirst = keyColon;
    }

    // The header: the first line, when it has no numbers where the other lines have them in a column.
    bool header = false;
    if (options.header == Choice::Yes) {
        header = true;
    } else if (options.header == Choice::Automatic && table.rows.size() >= 2 && !table.boldFirst) {
        const QStringList &first = table.rows.front();
        const bool textOnly = std::none_of(first.begin(), first.end(), startsWithNumber);
        bool numberColumn = false;
        for (qsizetype column = 0; column < first.size() && textOnly && !numberColumn; ++column) {
            numberColumn = std::all_of(table.rows.begin() + 1, table.rows.end(), [column](const QStringList &row) {
                return column < row.size() && startsWithNumber(row[column]);
            });
        }
        header = textOnly && numberColumn;
    }
    if (header) {
        table.header = table.rows.front();
        table.rows.erase(table.rows.begin());
    }
    if (options.boldFirst != Choice::Automatic)
        table.boldFirst = options.boldFirst == Choice::Yes;
    return table;
}

// ---- the user's pattern

struct Pattern
{
    QRegularExpression expression;
    QStringList names;
    std::vector<bool> bold;
};

std::optional<Pattern> compilePattern(const TableOptions &options, QString *error)
{
    Pattern pattern;
    if (options.regex) {
        pattern.expression.setPattern(options.pattern);
        if (!pattern.expression.isValid()) {
            if (error)
                *error = pattern.expression.errorString();
            return std::nullopt;
        }
        const QStringList names = pattern.expression.namedCaptureGroups();
        for (int group = 1; group <= pattern.expression.captureCount(); ++group) {
            pattern.names << (group < names.size() ? names[group] : QString());
            pattern.bold.push_back(false);
        }
        if (pattern.expression.captureCount() == 0) {
            if (error)
                *error = QCoreApplication::translate("wplus::MarkdownFormat", "The expression has no groups in brackets: they are the columns.");
            return std::nullopt;
        }
        return pattern;
    }

    // {Name}, {**Name}, {}, {-}; * any text; white space any white space.
    struct Part
    {
        bool token = false;
        QString text; // a literal, or the token's inside
    };
    std::vector<Part> parts;
    const QString &source = options.pattern;
    for (qsizetype i = 0; i < source.size();) {
        if (source.at(i) == QLatin1Char('{')) {
            const qsizetype close = source.indexOf(QLatin1Char('}'), i);
            if (close < 0) {
                if (error)
                    *error = QCoreApplication::translate("wplus::MarkdownFormat", "A \"{\" has no \"}\".");
                return std::nullopt;
            }
            parts.push_back({true, source.mid(i + 1, close - i - 1).trimmed()});
            i = close + 1;
            continue;
        }
        if (parts.empty() || parts.back().token)
            parts.push_back({});
        parts.back().text += source.at(i);
        ++i;
    }
    QString expression = QStringLiteral("^\\s*");
    for (size_t index = 0; index < parts.size(); ++index) {
        const Part &part = parts[index];
        if (part.token) {
            if (part.text == QLatin1String("-")) {
                expression += QStringLiteral("(?:.*?)");
                continue;
            }
            QString name = part.text;
            const bool strong = name.startsWith(QStringLiteral("**"));
            if (strong)
                name = name.mid(2);
            if (name.endsWith(QStringLiteral("**")))
                name.chop(2);
            pattern.names << name.trimmed();
            pattern.bold.push_back(strong);
            expression += QStringLiteral("(.*?)");
            continue;
        }
        // White space between two columns separates them; elsewhere it may be missing.
        const bool between = index > 0 && index + 1 < parts.size() && part.text.trimmed().isEmpty();
        if (between) {
            expression += QStringLiteral("\\s+");
            continue;
        }
        for (qsizetype i = 0; i < part.text.size(); ++i) {
            const QChar c = part.text.at(i);
            if (c.isSpace()) {
                const bool afterColumn = i == 0 && index > 0;
                while (i + 1 < part.text.size() && part.text.at(i + 1).isSpace())
                    ++i;
                // Right after a column and before more text it ends the column ("{V} *").
                expression += afterColumn && i + 1 < part.text.size() ? QStringLiteral("\\s+") : QStringLiteral("\\s*");
            } else if (c == QLatin1Char('*')) {
                expression += QStringLiteral(".*?");
            } else {
                expression += QRegularExpression::escape(QString(c));
            }
        }
    }
    expression += QStringLiteral("\\s*$");
    if (pattern.names.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("wplus::MarkdownFormat", "The pattern has no column: write {Name} where a column is.");
        return std::nullopt;
    }
    pattern.expression.setPattern(expression);
    return pattern;
}

Table patternTable(const QStringList &lines, const Pattern &pattern, const TableOptions &options)
{
    Table table;
    for (const QString &line : lines) {
        const QRegularExpressionMatch match = pattern.expression.match(line);
        QStringList cells;
        if (match.hasMatch()) {
            for (int group = 1; group <= pattern.expression.captureCount(); ++group) {
                QString cell = match.captured(group).trimmed();
                if (size_t(group - 1) < pattern.bold.size() && pattern.bold[size_t(group - 1)])
                    cell = bold(cell);
                cells << cell;
            }
        } else {
            cells << line; // kept, so nothing is lost
        }
        table.rows.push_back(cells);
    }
    const bool named = std::any_of(pattern.names.begin(), pattern.names.end(), [](const QString &name) { return !name.isEmpty(); });
    if (options.header == Choice::Yes && !table.rows.empty()) {
        table.header = table.rows.front();
        table.rows.erase(table.rows.begin());
    } else if (options.header == Choice::Automatic && named) {
        table.header = pattern.names;
    }
    table.boldFirst = options.boldFirst == Choice::Yes;
    return table;
}

} // namespace

Choice choiceFrom(const QString &value)
{
    if (value == QLatin1String("yes") || value == QLatin1String("1"))
        return Choice::Yes;
    if (value == QLatin1String("no") || value == QLatin1String("0"))
        return Choice::No;
    return Choice::Automatic;
}

QByteArray newTable(const NewTable &spec, QByteArrayView lineEnding, qsizetype *cellStart, qsizetype *cellEnd)
{
    Table table;
    const int columns = std::clamp(spec.columns, 1, 64);
    const int rows = std::clamp(spec.rows, 0, 1000);
    if (spec.headerRow) {
        for (int column = 0; column < columns; ++column)
            table.header << QCoreApplication::translate("wplus::MarkdownFormat", "Column %1").arg(column + 1);
    }
    for (int row = 0; row < rows; ++row) {
        QStringList cells;
        for (int column = 0; column < columns; ++column)
            cells << (column == 0 && spec.headerColumn ? QCoreApplication::translate("wplus::MarkdownFormat", "Row %1").arg(row + 1) : QString());
        table.rows.push_back(cells);
    }
    table.boldFirst = spec.headerColumn;
    const Codec codec;
    const QByteArray result = render(table, codec, lineEnding);
    // The first cell: the first header text, else the first body cell.
    const qsizetype afterPipe = 2;
    qsizetype start = afterPipe;
    qsizetype end = afterPipe;
    if (spec.headerRow) {
        end = start + table.header.front().toUtf8().size();
    } else if (rows > 0) {
        // Third line: header and delimiter come first.
        qsizetype line = 0;
        for (int i = 0; i < 2; ++i)
            line = result.indexOf('\n', line) + 1;
        start = line + afterPipe;
        end = start;
        if (spec.headerColumn) {
            start += 2; // inside "**"
            end = start + QCoreApplication::translate("wplus::MarkdownFormat", "Row %1").arg(1).toUtf8().size();
        }
    }
    if (cellStart)
        *cellStart = start;
    if (cellEnd)
        *cellEnd = end;
    return result;
}

std::optional<QByteArray> linesToTable(QByteArrayView text, const TableOptions &options, QByteArrayView lineEnding,
                                       QString *error)
{
    const Codec codec = codecFor(text);
    QStringList lines;
    for (QString line : codec.decode(text).split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        line = line.trimmed();
        if (!line.isEmpty())
            lines << line;
    }
    if (lines.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("wplus::MarkdownFormat", "There is no text to put into a table.");
        return std::nullopt;
    }
    Table table;
    if (options.pattern.trimmed().isEmpty()) {
        table = automaticTable(lines, options);
    } else {
        const std::optional<Pattern> pattern = compilePattern(options, error);
        if (!pattern)
            return std::nullopt;
        table = patternTable(lines, *pattern, options);
    }
    return render(table, codec, lineEnding);
}

} // namespace wplus::markdown
