#include "CsvSort.h"

#include "core/NaturalCompare.h"

#include <wplus/Csv.h>

#include <QCollator>
#include <QString>

#include <algorithm>
#include <vector>

namespace wplus::CsvSort {

namespace {

struct Record
{
    QByteArrayView text; // without its line ending
    QByteArray value;    // the sort column's value
};

// A date as yyyymmdd(+time) for comparing, from 2026-11-18, 18.11.2026 or 11/18/2026.
QByteArray dateKey(QByteArrayView v)
{
    v = v.trimmed();
    if (v.size() >= 10 && v[4] == '-')
        return v.toByteArray();
    if (v.size() >= 10 && v[2] == '.')
        return v.sliced(6, 4).toByteArray() + v.sliced(3, 2).toByteArray() + v.sliced(0, 2).toByteArray() + v.sliced(10).toByteArray();
    if (v.size() >= 10 && v[2] == '/')
        return v.sliced(6, 4).toByteArray() + v.sliced(0, 2).toByteArray() + v.sliced(3, 2).toByteArray() + v.sliced(10).toByteArray();
    return v.toByteArray();
}

} // namespace

std::optional<QByteArray> sort(QByteArrayView text, char separator, int column, bool descending, bool header)
{
    if (column < 0)
        return std::nullopt;
    // The records and the line ending they use.
    std::vector<Record> records;
    QByteArray newline = "\n";
    bool finalNewline = false;
    for (qsizetype start = 0; start < text.size();) {
        const qsizetype end = csv::recordEnd(text, start);
        QByteArrayView line = text.sliced(start, end - start);
        if (line.endsWith('\r')) {
            line.chop(1);
            newline = "\r\n";
        }
        finalNewline = end < text.size();
        Record record{line, {}};
        const std::vector<csv::Field> fields = csv::splitLine(line, separator);
        if (size_t(column) < fields.size())
            record.value = csv::value(line.sliced(fields[size_t(column)].start, fields[size_t(column)].length));
        records.push_back(record);
        start = end + 1;
    }
    // Blank records at the end stay there.
    size_t last = records.size();
    while (last > 0 && records[last - 1].text.trimmed().isEmpty())
        --last;
    const size_t first = header ? 1 : 0;
    if (last <= first + 1)
        return std::nullopt;

    // The column's kind: numbers or dates when most filled cells are.
    int numbers = 0;
    int dates = 0;
    int filled = 0;
    for (size_t i = first; i < last; ++i) {
        const csv::CellKind kind = csv::kindOf(records[i].value);
        filled += kind != csv::CellKind::Empty ? 1 : 0;
        numbers += kind == csv::CellKind::Number ? 1 : 0;
        dates += kind == csv::CellKind::Date ? 1 : 0;
    }
    const bool byNumber = filled > 0 && numbers * 10 >= filled * 8;
    const bool byDate = !byNumber && filled > 0 && dates * 10 >= filled * 8;
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    // Keys computed once.
    struct Key
    {
        size_t index;
        bool empty;
        double number;
        QByteArray date;
        QString text;
    };
    std::vector<Key> keys;
    keys.reserve(last - first);
    for (size_t i = first; i < last; ++i) {
        const QByteArray &v = records[i].value;
        Key key{i, v.trimmed().isEmpty(), 0, {}, {}};
        if (!key.empty) {
            if (byNumber)
                key.number = csv::numberOf(v);
            else if (byDate)
                key.date = dateKey(v);
            else
                key.text = QString::fromUtf8(v);
        }
        keys.push_back(std::move(key));
    }
    std::stable_sort(keys.begin(), keys.end(), [&](const Key &a, const Key &b) {
        if (a.empty != b.empty)
            return b.empty; // empty cells last, in both directions
        if (a.empty)
            return false;
        int order = 0;
        if (byNumber)
            order = a.number < b.number ? -1 : a.number > b.number ? 1 : 0;
        else if (byDate)
            order = a.date < b.date ? -1 : a.date > b.date ? 1 : 0;
        else
            order = naturalCompare(a.text, b.text, collator);
        return descending ? order > 0 : order < 0;
    });

    QByteArray out;
    out.reserve(text.size());
    const auto append = [&](size_t index, bool lastOne) {
        out += records[index].text;
        if (!lastOne || finalNewline)
            out += newline;
    };
    std::vector<size_t> order;
    for (size_t i = 0; i < first; ++i)
        order.push_back(i);
    for (const Key &key : keys)
        order.push_back(key.index);
    for (size_t i = last; i < records.size(); ++i)
        order.push_back(i);
    for (size_t i = 0; i < order.size(); ++i)
        append(order[i], i + 1 == order.size());
    return out;
}

} // namespace wplus::CsvSort
