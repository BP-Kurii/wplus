#include "CsvTableView.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "core/NaturalCompare.h"
#include "editor/DisplayFilterSet.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <wplus/Csv.h>
#include <wplus/PluginApi.h>

#include <QAbstractTableModel>
#include <QCache>
#include <QCollator>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <map>
#include <variant>

namespace wplus {

// The records of the document: their offsets, read on a worker thread; the fields of a row
// are read from the document when shown (and kept for the rows seen last).
class CsvTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    struct Records
    {
        std::vector<qint64> starts; // record starts (the header's too)
        std::vector<qint64> ends;   // without the line ending
        std::vector<qint64> lines;  // line numbers (0-based) of the starts
        int columns = 0;
        std::vector<quint8> numeric; // per column: 1 numbers, 2 dates
        bool tooLarge = false;
    };

    CsvTableModel(EditorView *view, const DisplayFilterSet *filters, QObject *parent)
        : QAbstractTableModel(parent)
        , m_view(view)
        , m_filters(filters)
        , m_rows(4000)
    {
    }
    ~CsvTableModel() override { stop(); }

    char separator() const { return m_separator; }
    bool header() const { return m_header; }
    bool loading() const { return m_loading; }
    bool tooLarge() const { return m_records.tooLarge; }
    int records() const { return int(m_records.starts.size()) - (m_header ? 1 : 0); }
    qint64 startOf(int row) const { return m_records.starts[size_t(row + (m_header ? 1 : 0))]; }
    quint8 kindOf(int column) const { return size_t(column) < m_records.numeric.size() ? m_records.numeric[size_t(column)] : 0; }

    // Reads the records again (after changes), on a worker thread.
    void load(char separator, bool header)
    {
        stop();
        m_separator = separator;
        m_header = header;
        m_loading = true;
        m_sortKeys.clear();
        if (!m_view)
            return;
        const PieceTable text = m_view->document()->snapshot();
        const quint64 generation = ++m_generation;
        m_thread = std::thread([this, text, separator, generation] {
            Records records;
            if (text.size() > CsvTableView::kMaxBytes) {
                records.tooLarge = true;
            } else {
                const QByteArray bytes = text.read(0, text.size());
                qint64 line = 0;
                std::vector<int> numbers;
                std::vector<int> dates;
                std::vector<int> filled;
                for (qsizetype start = 0; start < bytes.size() && !m_cancel;) {
                    const qsizetype end = csv::recordEnd(bytes, start);
                    QByteArrayView record = QByteArrayView(bytes).sliced(start, end - start);
                    if (record.endsWith('\r'))
                        record.chop(1);
                    if (!record.trimmed().isEmpty()) {
                        records.starts.push_back(start);
                        records.ends.push_back(start + record.size());
                        records.lines.push_back(line);
                        const std::vector<csv::Field> fields = csv::splitLine(record, separator);
                        records.columns = std::max(records.columns, int(fields.size()));
                        if (records.starts.size() <= 2000) { // the kinds of the columns from a sample
                            numbers.resize(size_t(records.columns));
                            dates.resize(size_t(records.columns));
                            filled.resize(size_t(records.columns));
                            for (size_t c = 0; c < fields.size(); ++c) {
                                const csv::CellKind kind = csv::kindOf(csv::value(record.sliced(fields[c].start, fields[c].length)));
                                filled[c] += kind != csv::CellKind::Empty ? 1 : 0;
                                numbers[c] += kind == csv::CellKind::Number ? 1 : 0;
                                dates[c] += kind == csv::CellKind::Date ? 1 : 0;
                            }
                        }
                    }
                    line += record.count('\n') + 1;
                    start = end + 1;
                }
                records.numeric.resize(size_t(records.columns));
                for (size_t c = 0; c < filled.size(); ++c)
                    records.numeric[c] = filled[c] > 0 && numbers[c] * 10 >= filled[c] * 8 ? 1
                                         : filled[c] > 0 && dates[c] * 10 >= filled[c] * 8 ? 2 : 0;
            }
            if (m_cancel)
                return;
            QMetaObject::invokeMethod(
                this,
                [this, records = std::move(records), generation]() mutable {
                    if (generation != m_generation)
                        return;
                    if (m_thread.joinable())
                        m_thread.join();
                    beginResetModel();
                    m_records = std::move(records);
                    m_rows.clear();
                    m_sortKeys.clear();
                    m_loading = false;
                    endResetModel();
                    emit loaded();
                },
                Qt::QueuedConnection);
        });
    }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : std::max(0, records()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : m_records.columns; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Vertical) // the line in the file
            return section < records() ? QVariant(m_records.lines[size_t(section + (m_header ? 1 : 0))] + 1) : QVariant();
        if (m_header && !m_records.starts.empty()) {
            const std::vector<QString> names = fieldsOf(-1);
            if (size_t(section) < names.size() && !names[size_t(section)].isEmpty())
                return names[size_t(section)];
        }
        return tr("Column %1").arg(section + 1);
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        if (role == Qt::TextAlignmentRole)
            return kindOf(index.column()) == 1 ? int(Qt::AlignRight | Qt::AlignVCenter) : int(Qt::AlignLeft | Qt::AlignVCenter);
        if (role != Qt::DisplayRole && role != Qt::EditRole && role != Qt::ToolTipRole)
            return {};
        const std::vector<QString> fields = fieldsOf(index.row());
        if (size_t(index.column()) >= fields.size())
            return QString();
        const QString &value = fields[size_t(index.column())];
        if (role == Qt::ToolTipRole)
            return value.size() > 60 ? value : QVariant();
        if (role == Qt::DisplayRole && value.contains(QLatin1Char('\n')))
            return QString(value).replace(QLatin1Char('\n'), QStringLiteral(" ↵ "));
        return value;
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        Qt::ItemFlags f = QAbstractTableModel::flags(index);
        if (m_view && !m_view->document()->isReadOnly())
            f |= Qt::ItemIsEditable;
        return f;
    }

    // A changed cell goes into the document: the field replaced, quoted as needed (one undo step).
    bool setData(const QModelIndex &index, const QVariant &value, int role) override
    {
        if (role != Qt::EditRole || !index.isValid() || !m_view || m_view->document()->isReadOnly())
            return false;
        Document *document = m_view->document();
        const size_t r = size_t(index.row() + (m_header ? 1 : 0));
        const qint64 start = m_records.starts[r];
        const QByteArray record = document->read(start, m_records.ends[r] - start);
        const std::vector<csv::Field> fields = csv::splitLine(record, m_separator);
        const QByteArray field = csv::quote(document->encodeText(value.toString()), m_separator);
        document->breakUndoGroup();
        if (size_t(index.column()) < fields.size()) {
            const csv::Field &f = fields[size_t(index.column())];
            document->replace(start + f.start, f.length, field);
        } else { // a cell after the record's last field
            QByteArray tail(qsizetype(index.column()) - qsizetype(fields.size()) + 1, m_separator);
            document->insert(m_records.ends[r], tail + field);
        }
        document->breakUndoGroup();
        return true;
    }

    // The sort key of every row in a column, computed once per column (numbers, dates, text).
    using SortKey = std::variant<std::monostate, double, QByteArray, QString>;
    const std::vector<SortKey> &sortKeys(int column) const
    {
        auto it = m_sortKeys.find(column);
        if (it != m_sortKeys.end())
            return it->second;
        std::vector<SortKey> keys;
        keys.reserve(size_t(std::max(0, records())));
        const Document *document = m_view->document();
        const quint8 kind = kindOf(column);
        for (int row = 0; row < records(); ++row) {
            const size_t r = size_t(row + (m_header ? 1 : 0));
            const QByteArray record = document->read(m_records.starts[r], m_records.ends[r] - m_records.starts[r]);
            const std::vector<csv::Field> fields = csv::splitLine(record, m_separator);
            if (size_t(column) >= fields.size()) {
                keys.emplace_back(std::monostate{});
                continue;
            }
            const QByteArray value = csv::value(QByteArrayView(record).sliced(fields[size_t(column)].start, fields[size_t(column)].length));
            if (value.trimmed().isEmpty())
                keys.emplace_back(std::monostate{});
            else if (kind == 1)
                keys.emplace_back(csv::numberOf(value));
            else if (kind == 2)
                keys.emplace_back(dateKey(value));
            else
                keys.emplace_back(decodeToString(value, document->textEncoding()));
        }
        return m_sortKeys.emplace(column, std::move(keys)).first->second;
    }

    // The fields of a data row (-1: the header), decoded.
    std::vector<QString> fieldsOf(int row) const
    {
        if (!m_view)
            return {};
        const int r = row + (m_header ? 1 : 0);
        if (r < 0 || size_t(r) >= m_records.starts.size())
            return {};
        if (const std::vector<QString> *cached = m_rows.object(r))
            return *cached;
        const Document *document = m_view->document();
        const qint64 start = m_records.starts[size_t(r)];
        const QByteArray record = document->read(start, m_records.ends[size_t(r)] - start);
        auto *fields = new std::vector<QString>;
        for (const csv::Field &f : csv::splitLine(record, m_separator)) {
            QString value = decodeToString(csv::value(QByteArrayView(record).sliced(f.start, f.length)), document->textEncoding());
            fields->push_back(m_filters ? m_filters->mask(value) : value);
        }
        const std::vector<QString> out = *fields;
        m_rows.insert(r, fields);
        return out;
    }

    static QByteArray dateKey(QByteArrayView v)
    {
        v = v.trimmed();
        if (v.size() >= 10 && v[2] == '.')
            return v.sliced(6, 4).toByteArray() + v.sliced(3, 2).toByteArray() + v.sliced(0, 2).toByteArray() + v.sliced(10).toByteArray();
        if (v.size() >= 10 && v[2] == '/')
            return v.sliced(6, 4).toByteArray() + v.sliced(0, 2).toByteArray() + v.sliced(3, 2).toByteArray() + v.sliced(10).toByteArray();
        return v.toByteArray();
    }

signals:
    void loaded();

private:
    void stop()
    {
        m_cancel = true;
        if (m_thread.joinable())
            m_thread.join();
        m_cancel = false;
    }

    QPointer<EditorView> m_view;
    const DisplayFilterSet *m_filters;
    Records m_records;
    char m_separator = ',';
    bool m_header = false;
    bool m_loading = false;
    mutable QCache<int, std::vector<QString>> m_rows;
    mutable std::map<int, std::vector<SortKey>> m_sortKeys;
    std::thread m_thread;
    std::atomic_bool m_cancel = false;
    quint64 m_generation = 0;
};

// Sorting by the column's kind (only the view) and the filter (any cell contains the text).
class CsvTableProxy : public QSortFilterProxyModel
{
public:
    explicit CsvTableProxy(CsvTableModel *model, QObject *parent)
        : QSortFilterProxyModel(parent)
        , m_model(model)
    {
        setSourceModel(model);
        m_collator.setCaseSensitivity(Qt::CaseInsensitive);
    }
    void setText(const QString &text)
    {
        m_text = text;
        invalidateRowsFilter();
    }

protected:
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
    {
        const auto &keys = m_model->sortKeys(left.column());
        const auto &a = keys[size_t(left.row())];
        const auto &b = keys[size_t(right.row())];
        const bool emptyA = std::holds_alternative<std::monostate>(a);
        const bool emptyB = std::holds_alternative<std::monostate>(b);
        if (emptyA != emptyB) // empty cells last in both directions
            return sortOrder() == Qt::AscendingOrder ? emptyB : emptyA;
        if (emptyA)
            return false;
        if (const double *x = std::get_if<double>(&a))
            return *x < std::get<double>(b);
        if (const QByteArray *x = std::get_if<QByteArray>(&a))
            return *x < std::get<QByteArray>(b);
        return naturalCompare(std::get<QString>(a), std::get<QString>(b), m_collator) < 0;
    }
    bool filterAcceptsRow(int row, const QModelIndex &) const override
    {
        if (m_text.isEmpty())
            return true;
        for (const QString &field : m_model->fieldsOf(row))
            if (field.contains(m_text, Qt::CaseInsensitive))
                return true;
        return false;
    }

private:
    CsvTableModel *m_model;
    QCollator m_collator;
    QString m_text;
};

CsvTableView::CsvTableView(EditorView *view, const DisplayFilterSet *filters, QWidget *parent)
    : QWidget(parent)
    , m_view(view)
    , m_model(new CsvTableModel(view, filters, this))
    , m_proxy(new CsvTableProxy(m_model, this))
    , m_table(new QTableView(this))
    , m_filter(new QLineEdit(this))
    , m_status(new QLabel(this))
    , m_reloadTimer(new QTimer(this))
    , m_filterTimer(new QTimer(this))
{
    setObjectName(QStringLiteral("csvTableView"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(6, 2, 6, 0);
    m_filter->setObjectName(QStringLiteral("csvTableFilter"));
    m_filter->setPlaceholderText(tr("Filter: rows containing..."));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(320);
    bar->addWidget(m_filter, 1);
    m_status->setObjectName(QStringLiteral("csvTableStatus"));
    bar->addWidget(m_status, 1);
    layout->addLayout(bar);

    m_table->setObjectName(QStringLiteral("csvTable"));
    m_table->setModel(m_proxy);
    m_table->setSortingEnabled(true);
    m_table->horizontalHeader()->setSortIndicatorShown(true);
    m_table->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder); // the file's order
    m_table->horizontalHeader()->setSectionsMovable(false);
    m_table->horizontalHeader()->setToolTip(tr("Click to sort the view by this column (the file keeps its order)"));
    m_table->verticalHeader()->setToolTip(tr("The line in the file"));
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 6);
    m_table->setWordWrap(false);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QWidget::customContextMenuRequested, this, [this](const QPoint &position) {
        const QModelIndex index = m_table->indexAt(position);
        if (!index.isValid())
            return;
        QMenu menu(this);
        menu.addAction(tr("Show in Text"), this, [this, index] { emit showInText(recordStart(index.row())); });
        menu.addAction(tr("Sort by File Order"), this, [this] { m_table->sortByColumn(-1, Qt::AscendingOrder); });
        menu.exec(m_table->viewport()->mapToGlobal(position));
    });
    layout->addWidget(m_table, 1);

    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(300);
    connect(m_reloadTimer, &QTimer::timeout, this, &CsvTableView::reload);
    m_filterTimer->setSingleShot(true);
    m_filterTimer->setInterval(250);
    connect(m_filterTimer, &QTimer::timeout, this, [this] {
        m_proxy->setText(m_filter->text());
        updateStatus();
    });
    connect(m_filter, &QLineEdit::textChanged, m_filterTimer, qOverload<>(&QTimer::start));
    connect(m_model, &CsvTableModel::loaded, this, [this] {
        m_proxy->setText(m_filter->text());
        updateStatus();
        m_table->resizeColumnsToContents();
        for (int c = 0; c < m_model->columnCount(); ++c)
            m_table->setColumnWidth(c, std::min(m_table->columnWidth(c), 360));
    });
    if (view) {
        Document *document = view->document();
        connect(document, &Document::contentsChanged, m_reloadTimer, qOverload<>(&QTimer::start));
        connect(document, &Document::reset, m_reloadTimer, qOverload<>(&QTimer::start));
        connect(view->structure(), &DocumentStructure::structureChanged, m_reloadTimer, qOverload<>(&QTimer::start));
    }
    reload();
}

CsvTableView::~CsvTableView() = default;

void CsvTableView::reload()
{
    if (!m_view)
        return;
    const BlockDecoration *block = m_view->csvBlock();
    char separator = block && block->language.size() == 1 ? char(block->language[0].unicode()) : 0;
    if (!separator) // not analyzed yet (or not formatted): from the text
        separator = csv::detectSeparator(m_view->document()->read(0, 64 * 1024));
    m_model->load(separator, m_view->csvHeaderShown());
    updateStatus();
}

void CsvTableView::setFilterText(const QString &text)
{
    m_filter->setText(text);
    m_filterTimer->stop();
    m_proxy->setText(text);
    updateStatus();
}

bool CsvTableView::isLoading() const
{
    return m_model->loading();
}

int CsvTableView::rowCount() const
{
    return m_proxy->rowCount();
}

int CsvTableView::recordCount() const
{
    return m_model->records();
}

QString CsvTableView::cell(int row, int column) const
{
    return m_proxy->index(row, column).data(Qt::EditRole).toString();
}

qint64 CsvTableView::recordStart(int row) const
{
    const QModelIndex source = m_proxy->mapToSource(m_proxy->index(row, 0));
    return source.isValid() ? m_model->startOf(source.row()) : -1;
}

void CsvTableView::updateStatus()
{
    const QLocale locale;
    if (m_model->tooLarge()) {
        m_status->setText(tr("The file is too large for the table view (at most %1 MB).").arg(kMaxBytes / (1024 * 1024)));
        return;
    }
    if (m_model->loading()) {
        m_status->setText(tr("Reading the rows…"));
        return;
    }
    const int all = m_model->records();
    const int shown = m_proxy->rowCount();
    m_status->setText(shown == all ? tr("%n row(s)", nullptr, all)
                                   : tr("%1 of %2 rows").arg(locale.toString(shown), locale.toString(all)));
}

} // namespace wplus

#include "CsvTableView.moc"
