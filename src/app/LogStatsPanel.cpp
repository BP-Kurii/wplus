#include "LogStatsPanel.h"

#include "app/LogFilterPanel.h"
#include "app/LogScanRunner.h"
#include "core/Document.h"
#include "core/LogStatistics.h"
#include "editor/DisplayFilterSet.h"
#include "editor/EditorTheme.h"
#include "editor/EditorView.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMutexLocker>
#include <QSortFilterProxyModel>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kSortRole = Qt::UserRole + 1;
constexpr int kLevelRole = Qt::UserRole + 2;

TokenKind kindOf(LogLevel level)
{
    switch (level) {
    case LogLevel::Error: return TokenKind::LogError;
    case LogLevel::Warning: return TokenKind::LogWarning;
    case LogLevel::Info: return TokenKind::LogInfo;
    case LogLevel::Debug: return TokenKind::LogDebug;
    case LogLevel::Trace: return TokenKind::LogTrace;
    case LogLevel::None: break;
    }
    return TokenKind::Plain;
}

} // namespace

// Copies of the groups' summaries (the statistics are filled on a worker thread).
class LogGroupModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { Level, Count, Pattern, First, Last, ColumnCount };
    struct Row
    {
        QString pattern;
        LogLevel level = LogLevel::None;
        qint64 count = 0;
        qint64 firstOffset = 0;
        qint64 firstLine = 0;
        qint64 lastOffset = 0;
        qint64 lastLine = 0;
    };
    LogGroupModel(const LogStatsPanel *panel, const DisplayFilterSet *filters, QObject *parent)
        : QAbstractTableModel(parent)
        , m_panel(panel)
        , m_filters(filters)
    {
    }
    std::vector<Row> rows;

    void clear()
    {
        beginResetModel();
        rows.clear();
        endResetModel();
    }
    // New groups are appended, existing ones change (count, last occurrence, pattern).
    void update(std::vector<Row> fresh)
    {
        const size_t old = rows.size();
        const size_t kept = std::min(old, fresh.size());
        for (size_t i = 0; i < kept; ++i)
            rows[i] = std::move(fresh[i]);
        if (kept > 0)
            emit dataChanged(index(0, 0), index(int(kept) - 1, ColumnCount - 1));
        if (fresh.size() > old) {
            beginInsertRows({}, int(old), int(fresh.size()) - 1);
            for (size_t i = old; i < fresh.size(); ++i)
                rows.push_back(std::move(fresh[i]));
            endInsertRows();
        }
    }

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        switch (section) {
        case Level: return tr("Level");
        case Count: return tr("Count");
        case Pattern: return tr("Entry");
        case First: return tr("First");
        case Last: return tr("Last");
        }
        return {};
    }
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || size_t(index.row()) >= rows.size())
            return {};
        const Row &row = rows[size_t(index.row())];
        if (role == kLevelRole)
            return int(row.level);
        if (role == kSortRole) {
            switch (index.column()) {
            case Level: return int(row.level);
            case Count: return row.count;
            case Pattern: return row.pattern;
            case First: return row.firstLine;
            case Last: return row.lastLine;
            }
        }
        if (role == Qt::ForegroundRole && index.column() == Level && m_panel->view())
            return m_panel->view()->theme().tokenColor(kindOf(row.level));
        if (role == Qt::TextAlignmentRole && index.column() == Count)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role == Qt::ToolTipRole && index.column() == Pattern)
            return text(row.pattern);
        if (role != Qt::DisplayRole)
            return {};
        switch (index.column()) {
        case Level: return levelName(row.level);
        case Count: return QLocale().toString(row.count);
        case Pattern: return row.pattern.isEmpty() ? tr("Other entries (too many different ones)") : text(row.pattern);
        case First: return place(row.firstOffset, row.firstLine);
        case Last: return place(row.lastOffset, row.lastLine);
        }
        return {};
    }
    static QString levelName(LogLevel level)
    {
        switch (level) {
        case LogLevel::Error: return tr("Error");
        case LogLevel::Warning: return tr("Warning");
        case LogLevel::Info: return tr("Info");
        case LogLevel::Debug: return tr("Debug");
        case LogLevel::Trace: return tr("Trace");
        case LogLevel::None: break;
        }
        return tr("Other");
    }

private:
    QString text(const QString &pattern) const { return m_filters ? m_filters->mask(pattern) : pattern; }
    // "Line 12 · 2026-11-17 10:00:00" (the entry's time stamp, read when shown)
    QString place(qint64 offset, qint64 line) const
    {
        QString out = tr("Line %1").arg(QLocale().toString(line + 1));
        const EditorView *view = m_panel->view();
        if (!view)
            return out;
        const QByteArray bytes = view->document()->read(offset, 80);
        const LogLevelMatch stamp = detectLogTimestamp(bytes);
        if (stamp.length > 0 && stamp.start <= 1)
            out += QStringLiteral(" · ") + QString::fromUtf8(bytes.mid(stamp.start, stamp.length));
        return out;
    }

    const LogStatsPanel *m_panel;
    const DisplayFilterSet *m_filters;
};

// Shows errors and warnings only, if wanted.
class LogGroupFilter : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    bool severeOnly = true;
    void changed() { invalidateRowsFilter(); }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (!severeOnly)
            return true;
        const auto level = LogLevel(sourceModel()->index(row, 0, parent).data(kLevelRole).toInt());
        return level == LogLevel::Error || level == LogLevel::Warning;
    }
};

LogStatsPanel::LogStatsPanel(EditorView *view, const DisplayFilterSet *filters, QWidget *parent)
    : QWidget(parent)
    , m_view(view)
    , m_filters(filters)
    , m_runner(new LogScanRunner(view, this))
    , m_model(new LogGroupModel(this, filters, this))
    , m_proxy(new LogGroupFilter(this))
    , m_severe(new QCheckBox(tr("Errors and warnings only"), this))
    , m_status(new QLabel(this))
    , m_occurrences(new QToolButton(this))
    , m_list(new QTreeView(this))
{
    setObjectName(QStringLiteral("logStatsPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 2, 0, 0);
    layout->setSpacing(2);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(6, 0, 2, 0);
    m_severe->setObjectName(QStringLiteral("logStatsSevere"));
    m_severe->setChecked(true);
    connect(m_severe, &QCheckBox::toggled, this, [this](bool on) {
        static_cast<LogGroupFilter *>(m_proxy)->severeOnly = on;
        static_cast<LogGroupFilter *>(m_proxy)->changed();
        refresh();
        emit optionsChanged();
    });
    bar->addWidget(m_severe);
    m_status->setObjectName(QStringLiteral("logStatsStatus"));
    bar->addWidget(m_status, 1);
    m_occurrences->setObjectName(QStringLiteral("logStatsOccurrences"));
    m_occurrences->setText(tr("Show All Occurrences"));
    m_occurrences->setToolTip(tr("Lists every entry of the chosen group in the log filter"));
    m_occurrences->setEnabled(false);
    connect(m_occurrences, &QToolButton::clicked, this, [this] {
        if (const QModelIndex current = m_list->currentIndex(); current.isValid())
            showOccurrencesOf(current.row());
    });
    bar->addWidget(m_occurrences);
    auto *close = new QToolButton(this);
    close->setObjectName(QStringLiteral("logStatsClose"));
    close->setAutoRaise(true);
    close->setText(QStringLiteral("✕"));
    close->setToolTip(tr("Close the log statistics"));
    connect(close, &QToolButton::clicked, this, &LogStatsPanel::closeRequested);
    bar->addWidget(close);
    layout->addLayout(bar);

    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(kSortRole);
    m_proxy->setDynamicSortFilter(true);
    m_list->setObjectName(QStringLiteral("logStatsList"));
    m_list->setModel(m_proxy);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(LogGroupModel::Count, Qt::DescendingOrder);
    m_list->setAllColumnsShowFocus(true);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(LogGroupModel::Pattern, QHeaderView::Stretch);
    m_list->header()->resizeSection(LogGroupModel::Level, 80);
    m_list->header()->resizeSection(LogGroupModel::Count, 80);
    m_list->header()->resizeSection(LogGroupModel::First, 200);
    m_list->header()->resizeSection(LogGroupModel::Last, 200);
    connect(m_list, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
        if (const int group = groupAt(index.row()); group >= 0)
            emit jumpRequested(m_model->rows[size_t(group)].firstOffset);
    });
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &current) { m_occurrences->setEnabled(current.isValid()); });
    connect(m_list, &QWidget::customContextMenuRequested, this, &LogStatsPanel::contextMenu);
    layout->addWidget(m_list, 1);

    connect(m_runner, &LogScanRunner::restarted, this, [this] {
        m_model->clear();
        refresh();
    });
    connect(m_runner, &LogScanRunner::batch, this, &LogStatsPanel::refresh);
    m_runner->setOptions(0, {}); // no lines for a filter: only the statistics
    m_runner->setStatistics(true);
    m_runner->restart();
}

LogStatsPanel::~LogStatsPanel() = default;

void LogStatsPanel::setEntryRules(const QStringList &rules)
{
    m_runner->setEntryRules(rules);
}

void LogStatsPanel::setVariableParts(const QStringList &parts)
{
    m_runner->setStatistics(true, parts);
}

bool LogStatsPanel::severeOnly() const
{
    return m_severe->isChecked();
}

void LogStatsPanel::setSevereOnly(bool on)
{
    m_severe->setChecked(on);
}

bool LogStatsPanel::isScanning() const
{
    return !m_runner->isDone();
}

int LogStatsPanel::rowCount() const
{
    return m_proxy->rowCount();
}

int LogStatsPanel::groupAt(int row) const
{
    const QModelIndex source = m_proxy->mapToSource(m_proxy->index(row, 0));
    return source.isValid() ? source.row() : -1;
}

QString LogStatsPanel::patternAt(int row) const
{
    const int group = groupAt(row);
    return group >= 0 ? m_model->rows[size_t(group)].pattern : QString();
}

qint64 LogStatsPanel::countAt(int row) const
{
    const int group = groupAt(row);
    return group >= 0 ? m_model->rows[size_t(group)].count : 0;
}

void LogStatsPanel::showOccurrencesOf(int row)
{
    const int group = groupAt(row);
    const std::shared_ptr<LogStatistics> statistics = m_runner->statistics();
    if (group < 0 || !statistics)
        return;
    std::vector<LogHit> hits;
    bool complete = true;
    {
        QMutexLocker lock(&statistics->mutex()); // the worker may be adding
        const LogStatistics::Group &g = statistics->groups()[size_t(group)];
        hits.reserve(g.offsets.size());
        for (size_t i = 0; i < g.offsets.size(); ++i)
            hits.push_back({g.offsets[i], g.lines[i], g.level, false});
        complete = qint64(g.offsets.size()) == g.count;
    }
    emit occurrencesRequested(m_model->rows[size_t(group)].pattern, hits, complete);
}

void LogStatsPanel::contextMenu(const QPoint &position)
{
    const QModelIndex index = m_list->indexAt(position);
    const int group = index.isValid() ? groupAt(index.row()) : -1;
    if (group < 0)
        return;
    const LogGroupModel::Row row = m_model->rows[size_t(group)];
    QMenu menu(this);
    menu.addAction(tr("Go to the First Occurrence"), this, [this, row] { emit jumpRequested(row.firstOffset); });
    menu.addAction(tr("Go to the Last Occurrence"), this, [this, row] { emit jumpRequested(row.lastOffset); });
    menu.addAction(tr("Show All Occurrences"), this, [this, index] { showOccurrencesOf(index.row()); });
    menu.addSeparator();
    menu.addAction(tr("Copy Entry"), this, [row] { QApplication::clipboard()->setText(row.pattern); });
    menu.exec(m_list->viewport()->mapToGlobal(position));
}

void LogStatsPanel::refresh()
{
    if (const std::shared_ptr<LogStatistics> statistics = m_runner->statistics()) {
        std::vector<LogGroupModel::Row> rows;
        {
            QMutexLocker lock(&statistics->mutex());
            rows.reserve(statistics->groups().size());
            for (const LogStatistics::Group &g : statistics->groups())
                rows.push_back({QString::fromUtf8(g.pattern), g.level, g.count, g.firstOffset, g.firstLine, g.lastOffset, g.lastLine});
        }
        m_model->update(std::move(rows));
    }
    QString status;
    if (!m_runner->isDone() && m_runner->scannedSize() > 0)
        status = tr("Scanning… %1 %").arg(m_runner->percent());
    else if (m_view && m_view->document()->isIndexing())
        status = tr("Waiting for the file to be read…");
    else
        status = tr("%n group(s)", nullptr, m_proxy->rowCount());
    m_status->setText(status);
}

// ---------------------------------------------------------------- the tabs

LogPanels::LogPanels(EditorView *view, const DisplayFilterSet *filters, QWidget *parent)
    : QTabWidget(parent)
    , m_view(view)
    , m_filters(filters)
{
    setObjectName(QStringLiteral("logPanels"));
    setDocumentMode(true);
    setTabsClosable(true);
    connect(this, &QTabWidget::tabCloseRequested, this, [this](int index) {
        if (widget(index) == m_filter)
            closeFilter();
        else
            closeStatistics();
    });
}

LogFilterPanel *LogPanels::ensureFilter()
{
    if (!m_filter) {
        m_filter = new LogFilterPanel(m_view, m_filters, this);
        m_filter->setEntryRules(m_entryRules);
        connect(m_filter, &LogFilterPanel::jumpRequested, this, &LogPanels::jumpRequested);
        connect(m_filter, &LogFilterPanel::closeRequested, this, &LogPanels::closeFilter);
        connect(m_filter, &LogFilterPanel::optionsChanged, this, &LogPanels::changed);
        insertTab(0, m_filter, tr("Filter"));
        emit changed();
    }
    setCurrentWidget(m_filter);
    return m_filter;
}

LogStatsPanel *LogPanels::ensureStatistics()
{
    if (!m_statistics) {
        m_statistics = new LogStatsPanel(m_view, m_filters, this);
        m_statistics->setEntryRules(m_entryRules);
        m_statistics->setVariableParts(m_variableParts);
        connect(m_statistics, &LogStatsPanel::jumpRequested, this, &LogPanels::jumpRequested);
        connect(m_statistics, &LogStatsPanel::closeRequested, this, &LogPanels::closeStatistics);
        connect(m_statistics, &LogStatsPanel::optionsChanged, this, &LogPanels::changed);
        connect(m_statistics, &LogStatsPanel::occurrencesRequested, this,
                [this](const QString &pattern, const std::vector<LogHit> &hits, bool complete) {
                    LogFilterPanel *filter = ensureFilter();
                    filter->showOccurrences(pattern, hits, complete);
                });
        addTab(m_statistics, tr("Statistics"));
        emit changed();
    }
    setCurrentWidget(m_statistics);
    return m_statistics;
}

void LogPanels::closeFilter()
{
    if (!m_filter)
        return;
    removeTab(indexOf(m_filter));
    m_filter->deleteLater(); // it may be in its own signal (its close button)
    m_filter = nullptr;
    emit changed();
    if (count() == 0)
        emit emptied();
}

void LogPanels::closeStatistics()
{
    if (!m_statistics)
        return;
    removeTab(indexOf(m_statistics));
    m_statistics->deleteLater(); // it may be in its own signal (its close button)
    m_statistics = nullptr;
    emit changed();
    if (count() == 0)
        emit emptied();
}

void LogPanels::setRules(const QStringList &entryRules, const QStringList &variableParts)
{
    m_entryRules = entryRules;
    m_variableParts = variableParts;
    if (m_filter)
        m_filter->setEntryRules(entryRules);
    if (m_statistics) {
        m_statistics->setEntryRules(entryRules);
        m_statistics->setVariableParts(variableParts);
    }
}

} // namespace wplus

#include "LogStatsPanel.moc"
