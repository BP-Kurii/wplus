#include "CsvPlugin.h"

#include <wplus/Csv.h>

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace wplus {

namespace {

// Characters of a UTF-8 value (continuation bytes do not count).
int characters(QByteArrayView value)
{
    int n = 0;
    for (const char c : value)
        n += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
    return n;
}

// The first records of a text: their fields' values.
std::vector<std::vector<QByteArray>> sampleRows(QByteArrayView text, char separator, int count)
{
    std::vector<std::vector<QByteArray>> rows;
    for (qsizetype start = 0; start < text.size() && int(rows.size()) < count;) {
        const qsizetype end = csv::recordEnd(text, start);
        QByteArrayView line = text.sliced(start, end - start);
        if (line.endsWith('\r'))
            line.chop(1);
        if (!line.trimmed().isEmpty()) {
            std::vector<QByteArray> row;
            for (const csv::Field &field : csv::splitLine(line, separator))
                row.push_back(csv::value(line.sliced(field.start, field.length)));
            rows.push_back(std::move(row));
        }
        start = end + 1;
    }
    return rows;
}

// The separator of one line (highlighting is line-local): tab, ';', '|', ',' outside quotes, in
// this order, so decimal commas in a ';' file ("1,5;2,3") do not split it.
char lineSeparator(QByteArrayView line)
{
    bool quoted = false;
    bool seen[4] = {false, false, false, false};
    for (const char c : line) {
        if (c == '"')
            quoted = !quoted;
        else if (!quoted)
            seen[0] |= c == '\t', seen[1] |= c == ';', seen[2] |= c == '|', seen[3] |= c == ',';
    }
    return seen[0] ? '\t' : seen[1] ? ';' : seen[2] ? '|' : ',';
}

// Each column in a color of its own, as "rainbow" CSV tools do.
class CsvHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const char separator = lineSeparator(line);
        static constexpr TokenKind kColors[] = {TokenKind::Key, TokenKind::String, TokenKind::Number,
                                                TokenKind::Keyword, TokenKind::Type, TokenKind::Variable};
        const std::vector<csv::Field> fields = csv::splitLine(line, separator);
        for (size_t i = 0; i < fields.size(); ++i) {
            const csv::Field &field = fields[i];
            if (field.length > 0)
                tokens.push_back({field.start, field.length, kColors[i % std::size(kColors)]});
            const qsizetype at = field.start + field.length;
            if (at < line.size() && line[at] == separator)
                tokens.push_back({at, 1, TokenKind::Punctuation});
        }
    }
};

} // namespace

int CsvFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == QLatin1String("csv") || suffix == QLatin1String("tsv") || suffix == QLatin1String("tab") || suffix == QLatin1String("psv"))
        return 90;
    Q_UNUSED(head);
    return 0;
}

SyntaxHighlighter *CsvFormat::createHighlighter() const
{
    return new CsvHighlighter;
}

StructureTree CsvFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled)
    const
{
    return analyzeFile(text, QString(), cancelled);
}

StructureTree CsvFormat::analyzeFile(QByteArrayView text, const QString &filePath, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    if (text.isEmpty())
        return tree;
    const char separator = csv::detectSeparator(text.first(std::min<qsizetype>(text.size(), 64 * 1024)),
                                                QFileInfo(filePath).suffix());
    const std::vector<std::vector<QByteArray>> rows = sampleRows(text, separator, kSampleRows);
    if (rows.empty() || cancelled)
        return tree;
    const bool header = csv::looksLikeHeader(std::vector<std::vector<QByteArray>>(rows.begin(), rows.begin() + std::min<size_t>(rows.size(), 60)));
    size_t columns = 0;
    for (const auto &row : rows)
        columns = std::max(columns, row.size());
    BlockDecoration block;
    block.kind = BlockDecoration::Kind::Columns;
    block.start = 0;
    block.end = text.size();
    block.language = QString(QLatin1Char(separator));
    block.columns.assign(columns, 1);
    block.alignments.assign(columns, 0);
    std::vector<int> numbers(columns, 0);
    std::vector<int> filled(columns, 0);
    for (size_t r = 0; r < rows.size(); ++r) {
        for (size_t c = 0; c < rows[r].size(); ++c) {
            block.columns[c] = std::min(kMaxWidth, std::max(block.columns[c], characters(rows[r][c])));
            if (r == 0 && header)
                continue;
            const csv::CellKind kind = csv::kindOf(rows[r][c]);
            filled[c] += kind != csv::CellKind::Empty ? 1 : 0;
            numbers[c] += kind == csv::CellKind::Number ? 1 : 0;
        }
    }
    for (size_t c = 0; c < columns; ++c) // numbers right-aligned
        block.alignments[c] = filled[c] > 0 && numbers[c] * 10 >= filled[c] * 8 ? 2 : 0;
    if (header)
        block.headerBackground = QColor(Qt::gray); // a mark: the view uses the theme's colors
    tree.blocks.push_back(block);
    return tree;
}

// ---------------------------------------------------------------- Convert To

bool CsvDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const
{
    Q_UNUSED(notes);
    Q_UNUSED(error);
    const char separator = csv::detectSeparator(text.first(std::min<qsizetype>(text.size(), 64 * 1024)));
    const std::vector<std::vector<QByteArray>> rows = sampleRows(text, separator, std::numeric_limits<int>::max());
    const bool header = csv::looksLikeHeader(std::vector<std::vector<QByteArray>>(rows.begin(), rows.begin() + std::min<size_t>(rows.size(), 60)));
    value = DataValue::array();
    for (size_t r = header ? 1 : 0; r < rows.size(); ++r) {
        if (header) {
            DataValue object = DataValue::object();
            for (size_t c = 0; c < rows[r].size(); ++c) {
                const QString key = c < rows.front().size() ? QString::fromUtf8(rows.front()[c]) : QStringLiteral("column%1").arg(c + 1);
                object.members.emplace_back(key, plainDataValue(QString::fromUtf8(rows[r][c])));
            }
            value.items.push_back(std::move(object));
        } else {
            DataValue array = DataValue::array();
            for (const QByteArray &cell : rows[r])
                array.items.push_back(plainDataValue(QString::fromUtf8(cell)));
            value.items.push_back(std::move(array));
        }
    }
    return true;
}

namespace {

QJsonValue toJson(const DataValue &value)
{
    switch (value.kind) {
    case DataValue::Kind::Null: return QJsonValue::Null;
    case DataValue::Kind::Bool: return value.text == QLatin1String("true");
    case DataValue::Kind::Number: return value.text.toDouble();
    case DataValue::Kind::String: return value.text;
    case DataValue::Kind::Object: {
        QJsonObject object;
        for (const auto &[key, member] : value.members)
            object.insert(key, toJson(member));
        return object;
    }
    case DataValue::Kind::Array: {
        QJsonArray array;
        for (const DataValue &item : value.items)
            array.append(toJson(item));
        return array;
    }
    }
    return {};
}

QByteArray cellText(const DataValue &value, bool &nested)
{
    if (value.kind == DataValue::Kind::Null)
        return {};
    if (value.isScalar())
        return value.text.toUtf8();
    nested = true;
    const QJsonValue json = toJson(value);
    return json.isObject() ? QJsonDocument(json.toObject()).toJson(QJsonDocument::Compact)
                           : QJsonDocument(json.toArray()).toJson(QJsonDocument::Compact);
}

} // namespace

bool CsvDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
                             QString &error) const
{
    const char separator = ',';
    const QByteArray newline = options.newline.isEmpty() ? QByteArray("\n") : options.newline;
    // The rows: the array's items, or the single object/value as one row.
    std::vector<const DataValue *> rows;
    if (value.kind == DataValue::Kind::Array) {
        for (const DataValue &item : value.items)
            rows.push_back(&item);
    } else {
        rows.push_back(&value);
    }
    const bool objects = std::any_of(rows.begin(), rows.end(), [](const DataValue *row) { return row->kind == DataValue::Kind::Object; });
    bool nested = false;
    const auto line = [&](const std::vector<QByteArray> &cells) {
        QByteArray out;
        for (size_t c = 0; c < cells.size(); ++c)
            out += (c ? QByteArray(1, separator) : QByteArray()) + csv::quote(cells[c], separator);
        text += out + newline;
    };
    if (objects) {
        QStringList keys; // every key, in the order of first appearance
        for (const DataValue *row : rows)
            for (const auto &[key, member] : row->members)
                if (!keys.contains(key))
                    keys << key;
        std::vector<QByteArray> header;
        for (const QString &key : keys)
            header.push_back(key.toUtf8());
        line(header);
        for (const DataValue *row : rows) {
            std::vector<QByteArray> cells;
            for (const QString &key : keys) {
                const DataValue *member = row->member(key);
                cells.push_back(member ? cellText(*member, nested) : QByteArray());
            }
            line(cells);
        }
    } else {
        for (const DataValue *row : rows) {
            std::vector<QByteArray> cells;
            if (row->kind == DataValue::Kind::Array) {
                for (const DataValue &item : row->items)
                    cells.push_back(cellText(item, nested));
            } else {
                cells.push_back(cellText(*row, nested));
            }
            line(cells);
        }
    }
    if (nested)
        notes << QCoreApplication::translate("wplus::CsvPlugin", "Nested values were written as JSON in their cells.");
    Q_UNUSED(error);
    return true;
}

QString CsvPlugin::name() const
{
    return tr("CSV");
}

QString CsvPlugin::description() const
{
    return tr("Columns in colors, aligned with View > Format Automatically, and conversion to JSON, YAML and XML for CSV and TSV files.");
}

void CsvPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    host.addFormat(&m_format);
}

void CsvPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
