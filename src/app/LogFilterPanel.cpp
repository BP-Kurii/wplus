#include "LogFilterPanel.h"

#include "app/LogScanRunner.h"
#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/DisplayFilterSet.h"
#include "editor/EditorTheme.h"
#include "editor/EditorView.h"

#include <QAbstractListModel>
#include <QApplication>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr qint64 kShownBytes = 1000; // of a line in the list

} // namespace

// The hits as rows; the text of a row is read from the document when it is painted.
class LogHitModel : public QAbstractListModel
{
public:
    using QAbstractListModel::QAbstractListModel;
    std::vector<LogHit> hits;
    std::vector<LogHit> pending; // the unterminated last line
    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(std::min<size_t>(hits.size() + pending.size(), size_t(INT_MAX)));
    }
    QVariant data(const QModelIndex &, int) const override { return {}; }
    const LogHit &at(int row) const { return size_t(row) < hits.size() ? hits[size_t(row)] : pending[size_t(row) - hits.size()]; }
    void append(std::vector<LogHit> &more, std::vector<LogHit> &&newPending)
    {
        const int oldPending = int(pending.size());
        if (oldPending > 0) {
            beginRemoveRows({}, int(hits.size()), int(hits.size()) + oldPending - 1);
            pending.clear();
            endRemoveRows();
        }
        if (!more.empty()) {
            beginInsertRows({}, int(hits.size()), int(hits.size() + more.size()) - 1);
            hits.insert(hits.end(), more.begin(), more.end());
            endInsertRows();
        }
        if (!newPending.empty()) {
            beginInsertRows({}, int(hits.size()), int(hits.size() + newPending.size()) - 1);
            pending = std::move(newPending);
            endInsertRows();
        }
    }
    void clear()
    {
        beginResetModel();
        hits.clear();
        pending.clear();
        endResetModel();
    }
};

namespace {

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

// A row: the line number, then the line in the editor's font and colors, the level word in its
// color, error and warning lines with their faint background.
class LogHitDelegate : public QStyledItemDelegate
{
public:
    LogHitDelegate(LogHitModel *model, const LogFilterPanel *panel, const DisplayFilterSet *filters)
        : QStyledItemDelegate(const_cast<LogFilterPanel *>(panel))
        , m_model(model)
        , m_panel(panel)
        , m_filters(filters)
    {
    }
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {option.rect.width(), QFontMetrics(font()).height() + 2};
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const EditorView *view = m_panel->view();
        if (!view)
            return;
        const EditorTheme &theme = view->theme();
        const LogHit &hit = m_model->at(index.row());
        const Document *document = view->document();
        QByteArray bytes = document->read(hit.offset, kShownBytes);
        if (const qsizetype end = bytes.indexOf('\n'); end >= 0)
            bytes.truncate(end);
        if (bytes.endsWith('\r'))
            bytes.chop(1);
        const QRect rect = option.rect;
        const bool selected = option.state & QStyle::State_Selected;
        painter->save();
        QColor background = theme.background;
        if (const QColor tint = theme.lineTint(kindOf(hit.level)); tint.isValid())
            background = tint;
        painter->fillRect(rect, selected ? theme.selection : background);
        painter->setFont(font());
        const QFontMetrics metrics(font());
        // Line number
        const int numberWidth = metrics.horizontalAdvance(QStringLiteral("0")) * 10;
        painter->fillRect(QRect(rect.left(), rect.top(), numberWidth + 8, rect.height()), theme.gutterBackground);
        painter->setPen(theme.lineNumber);
        painter->drawText(QRect(rect.left(), rect.top(), numberWidth, rect.height()), Qt::AlignRight | Qt::AlignVCenter,
                          QString::number(hit.line + 1));
        // The line: before the level word, the word, after it.
        const Encoding encoding = document->textEncoding();
        const LogLevelMatch match = hit.continuation ? LogLevelMatch{} : detectLogLevel(bytes);
        const auto decoded = [&](qsizetype from, qsizetype length) {
            const QString text = decodeToString(bytes.mid(from, length), encoding);
            return m_filters ? m_filters->mask(text) : text;
        };
        int x = rect.left() + numberWidth + 14;
        const int baseline = rect.top() + (rect.height() + metrics.ascent() - metrics.descent()) / 2;
        const auto draw = [&](const QString &text, const QColor &color, bool bold) {
            QFont f = font();
            f.setBold(bold);
            painter->setFont(f);
            painter->setPen(color);
            painter->drawText(x, baseline, text);
            x += QFontMetrics(f).horizontalAdvance(text);
        };
        const QColor plain = hit.continuation ? theme.lineNumber : theme.text;
        if (match.length > 0) {
            draw(decoded(0, match.start), plain, false);
            draw(decoded(match.start, match.length), theme.tokenColor(kindOf(match.level)), true);
            draw(decoded(match.start + match.length, -1), plain, false);
        } else {
            draw(decoded(0, -1), plain, false);
        }
        painter->restore();
    }
    QFont font() const { return m_panel->view() ? m_panel->view()->font() : QApplication::font(); }

private:
    LogHitModel *m_model;
    const LogFilterPanel *m_panel;
    const DisplayFilterSet *m_filters;
};

} // namespace


LogFilterPanel::LogFilterPanel(EditorView *view, const DisplayFilterSet *filters, QWidget *parent)
    : QWidget(parent)
    , m_view(view)
    , m_filters(filters)
    , m_runner(new LogScanRunner(view, this))
    , m_textEdit(new QLineEdit(this))
    , m_status(new QLabel(this))
    , m_clearOccurrences(new QToolButton(this))
    , m_list(new QListView(this))
    , m_model(new LogHitModel(this))
{
    setObjectName(QStringLiteral("logFilterPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 2, 0, 0);
    layout->setSpacing(2);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(6, 0, 2, 0);
    const struct
    {
        LogLevel level;
        const char *name;
    } boxes[] = {{LogLevel::Error, "logFilterError"}, {LogLevel::Warning, "logFilterWarning"}, {LogLevel::Info, "logFilterInfo"},
                 {LogLevel::Debug, "logFilterDebug"}, {LogLevel::Trace, "logFilterTrace"}, {LogLevel::None, "logFilterOther"}};
    for (const auto &box : boxes) {
        auto *check = new QCheckBox(this);
        check->setObjectName(QLatin1String(box.name));
        check->setChecked(kDefaultLevels & LogScanOptions::bit(box.level));
        connect(check, &QCheckBox::toggled, this, [this] {
            readOptions();
            emit optionsChanged();
        });
        m_levelBoxes[int(box.level)] = check;
        bar->addWidget(check);
    }
    m_levelBoxes[int(LogLevel::None)]->setToolTip(tr("Lines without a recognized level"));
    m_textEdit->setObjectName(QStringLiteral("logFilterText"));
    m_textEdit->setPlaceholderText(tr("Containing text"));
    m_textEdit->setClearButtonEnabled(true);
    m_textEdit->setMaximumWidth(260);
    connect(m_textEdit, &QLineEdit::textChanged, this, [this] {
        readOptions();
        emit optionsChanged();
    });
    bar->addWidget(m_textEdit, 1);
    m_status->setObjectName(QStringLiteral("logFilterStatus"));
    m_status->setTextFormat(Qt::PlainText);
    bar->addWidget(m_status, 1);
    m_clearOccurrences->setObjectName(QStringLiteral("logFilterBack"));
    m_clearOccurrences->setText(tr("Back to the Filter"));
    m_clearOccurrences->setToolTip(tr("Shows the lines of the chosen levels again"));
    m_clearOccurrences->hide();
    connect(m_clearOccurrences, &QToolButton::clicked, this, &LogFilterPanel::clearOccurrences);
    bar->addWidget(m_clearOccurrences);
    auto *close = new QToolButton(this);
    close->setObjectName(QStringLiteral("logFilterClose"));
    close->setAutoRaise(true);
    close->setText(QStringLiteral("✕"));
    close->setToolTip(tr("Close the log filter"));
    connect(close, &QToolButton::clicked, this, &LogFilterPanel::closeRequested);
    bar->addWidget(close);
    layout->addLayout(bar);

    m_list->setObjectName(QStringLiteral("logFilterList"));
    m_list->setModel(m_model);
    m_list->setItemDelegate(new LogHitDelegate(m_model, this, m_filters));
    m_list->setUniformItemSizes(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setFrameShape(QFrame::NoFrame);
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &current) {
        if (current.isValid())
            emit jumpRequested(m_model->at(current.row()).offset);
    });
    connect(m_list, &QListView::clicked, this, [this](const QModelIndex &index) {
        if (index.isValid())
            emit jumpRequested(m_model->at(index.row()).offset);
    });
    layout->addWidget(m_list, 1);

    connect(m_runner, &LogScanRunner::restarted, this, [this] {
        if (!showsOccurrences())
            m_model->clear();
        updateLabels();
    });
    connect(m_runner, &LogScanRunner::batch, this, [this](const std::vector<LogHit> &hits, const std::vector<LogHit> &pending, bool) {
        if (!showsOccurrences()) {
            QScrollBar *scroll = m_list->verticalScrollBar();
            const bool atBottom = m_model->rowCount() > 0 && scroll->value() == scroll->maximum();
            std::vector<LogHit> more = hits;
            m_model->append(more, std::vector<LogHit>(pending));
            if (atBottom)
                m_list->scrollToBottom(); // follow mode: new lines come in view
        }
        updateLabels();
    });
    readOptions();
    m_runner->restart();
}

LogFilterPanel::~LogFilterPanel() = default;

const std::vector<LogHit> &LogFilterPanel::hits() const
{
    return m_model->hits;
}

bool LogFilterPanel::isScanning() const
{
    return !m_runner->isDone();
}

qint64 LogFilterPanel::count(LogLevel level) const
{
    return m_runner->state().counts[size_t(level)];
}

quint8 LogFilterPanel::levels() const
{
    return m_runner->options().levels;
}

LogEntryStart LogFilterPanel::entryStart() const
{
    return m_runner->options().entryStart;
}

void LogFilterPanel::readOptions()
{
    quint8 levels = 0;
    for (int i = 0; i < kLogLevelCount; ++i) {
        if (m_levelBoxes[i] && m_levelBoxes[i]->isChecked())
            levels |= LogScanOptions::bit(LogLevel(i));
    }
    if (showsOccurrences())
        clearOccurrences();
    m_runner->setOptions(levels, m_textEdit->text().toUtf8()); // ASCII case-insensitive; other bytes as typed
}

void LogFilterPanel::setLevels(quint8 levels)
{
    for (int i = 0; i < kLogLevelCount; ++i) {
        const QSignalBlocker blocker(m_levelBoxes[i]);
        m_levelBoxes[i]->setChecked(levels & LogScanOptions::bit(LogLevel(i)));
    }
    readOptions();
}

QString LogFilterPanel::text() const
{
    return m_textEdit->text();
}

void LogFilterPanel::setText(const QString &text)
{
    {
        const QSignalBlocker blocker(m_textEdit);
        m_textEdit->setText(text);
    }
    readOptions();
}

void LogFilterPanel::setEntryRules(const QStringList &rules)
{
    m_runner->setEntryRules(rules);
}

void LogFilterPanel::setFilterControlsEnabled(bool on)
{
    for (QCheckBox *box : m_levelBoxes)
        box->setEnabled(on);
    m_textEdit->setEnabled(on);
    m_clearOccurrences->setVisible(!on);
}

void LogFilterPanel::showOccurrences(const QString &pattern, std::vector<LogHit> hits, bool complete)
{
    m_occurrencesOf = pattern.isEmpty() ? QStringLiteral("…") : pattern;
    m_occurrencesComplete = complete;
    m_model->clear();
    m_model->append(hits, {});
    setFilterControlsEnabled(false);
    updateLabels();
    if (m_model->rowCount() > 0) {
        m_list->setCurrentIndex(m_model->index(0, 0));
        m_list->setFocus();
    }
}

void LogFilterPanel::clearOccurrences()
{
    if (!showsOccurrences())
        return;
    m_occurrencesOf.clear();
    setFilterControlsEnabled(true);
    m_runner->restart(); // the filter's lines again
}

void LogFilterPanel::updateLabels()
{
    const QString names[kLogLevelCount] = {tr("Other"), tr("Trace"), tr("Debug"), tr("Info"), tr("Warnings"), tr("Errors")};
    const QLocale locale;
    for (int i = 0; i < kLogLevelCount; ++i)
        m_levelBoxes[i]->setText(QStringLiteral("%1 (%2)").arg(names[i], locale.toString(m_runner->state().counts[size_t(i)])));
    const int rows = int(std::min<size_t>(m_model->hits.size() + m_model->pending.size(), INT_MAX));
    QString status;
    if (showsOccurrences()) {
        status = tr("%n occurrence(s) of: %1", nullptr, rows).arg(m_occurrencesOf);
        if (!m_occurrencesComplete)
            status += QLatin1Char(' ') + tr("(not all are kept)");
    } else if (!m_runner->isDone() && m_runner->scannedSize() > 0) {
        status = tr("Scanning… %1 %").arg(m_runner->percent());
    } else if (m_view && m_view->document()->isIndexing()) {
        status = tr("Waiting for the file to be read…");
    } else {
        status = tr("%n line(s)", nullptr, rows);
        if (m_runner->state().truncated)
            status += QLatin1Char(' ') + tr("(only the first %1)").arg(locale.toString(qulonglong(m_runner->options().maxHits)));
    }
    m_status->setText(status);
}

} // namespace wplus
