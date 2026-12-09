#include "ValueSearchPanel.h"

#include "DocumentPage.h"
#include "core/Document.h"
#include "core/ValuePath.h"
#include "editor/BinaryAnalysis.h"
#include "editor/BinaryQuery.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QThreadPool>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

enum Column { OffsetColumn, ValueColumn, PathColumn };
constexpr int kOffsetRole = Qt::UserRole;
constexpr int kLengthRole = Qt::UserRole + 1;

QString offsetText(qint64 offset)
{
    return QStringLiteral("0x%1").arg(QString::number(offset, 16).toUpper().rightJustified(8, QLatin1Char('0')));
}

struct Found
{
    qint64 offset = 0;
    qint64 length = 0;
    QString value;
    QString path;
};

} // namespace

ValueSearchPanel::ValueSearchPanel(QWidget *parent)
    : QWidget(parent)
    , m_mode(new QComboBox(this))
    , m_pages(new QStackedWidget(this))
    , m_value(new QLineEdit(this))
    , m_kind(new QComboBox(this))
    , m_size(new QComboBox(this))
    , m_order(new QComboBox(this))
    , m_aligned(new QCheckBox(tr("&Aligned only"), this))
    , m_selectionOnly(new QCheckBox(tr("Only in the &selection"), this))
    , m_path(new QLineEdit(this))
    , m_find(new QPushButton(tr("&Find"), this))
    , m_summary(new QLabel(this))
    , m_results(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("valueSearchPanel"));
    m_mode->setObjectName(QStringLiteral("valueSearchMode"));
    m_mode->addItem(tr("Value"), int(Mode::Value));
    m_mode->addItem(tr("Structure path (XPath, JSONPath)"), int(Mode::Path));

    // Value
    m_value->setObjectName(QStringLiteral("valueSearchValue"));
    m_value->setPlaceholderText(tr("42, 0x2A, -1, 10..20, > 100, 3.14 +- 0.01"));
    m_value->setClearButtonEnabled(true);
    m_kind->setObjectName(QStringLiteral("valueSearchKind"));
    m_kind->addItem(tr("Unsigned integer"), int(ValueSearch::Kind::Unsigned));
    m_kind->addItem(tr("Signed integer"), int(ValueSearch::Kind::Signed));
    m_kind->addItem(tr("Floating point"), int(ValueSearch::Kind::Float));
    m_size->setObjectName(QStringLiteral("valueSearchSize"));
    const auto fillSizes = [this] {
        const bool isFloat = ValueSearch::Kind(m_kind->currentData().toInt()) == ValueSearch::Kind::Float;
        const int old = m_size->currentData().toInt();
        m_size->clear();
        for (const int size : isFloat ? std::vector<int>{4, 8} : std::vector<int>{1, 2, 4, 8})
            m_size->addItem(isFloat ? (size == 4 ? tr("4 bytes (float)") : tr("8 bytes (double)")) : tr("%n byte(s)", nullptr, size),
                            size);
        const int index = m_size->findData(old > 0 ? old : 4);
        m_size->setCurrentIndex(index >= 0 ? index : m_size->count() - 1);
    };
    fillSizes();
    connect(m_kind, &QComboBox::currentIndexChanged, this, fillSizes);
    m_order->setObjectName(QStringLiteral("valueSearchOrder"));
    m_order->addItem(tr("Little endian (Intel)"), false);
    m_order->addItem(tr("Big endian (Motorola, network)"), true);
    m_aligned->setObjectName(QStringLiteral("valueSearchAligned"));
    m_aligned->setToolTip(tr("Only offsets that are a multiple of the size"));
    auto *valuePage = new QWidget(m_pages);
    auto *valueForm = new QFormLayout(valuePage);
    valueForm->setContentsMargins(0, 0, 0, 0);
    valueForm->addRow(tr("&Value:"), m_value);
    valueForm->addRow(tr("&Type:"), m_kind);
    valueForm->addRow(tr("Si&ze:"), m_size);
    valueForm->addRow(tr("&Byte order:"), m_order);
    valueForm->addRow(m_aligned);

    // Structure path
    m_path->setObjectName(QStringLiteral("valueSearchPath"));
    m_path->setPlaceholderText(QStringLiteral("//file[method='DEFLATED']/name"));
    m_path->setClearButtonEnabled(true);
    auto *pathPage = new QWidget(m_pages);
    auto *pathForm = new QFormLayout(pathPage);
    pathForm->setContentsMargins(0, 0, 0, 0);
    pathForm->addRow(tr("&Path:"), m_path);
    auto *pathNote = new QLabel(tr("Over the parts of the file's format and its applied structures (View > Apply Structure). "
                                   "Attributes: @offset, @size, @type."),
                                pathPage);
    pathNote->setWordWrap(true);
    pathNote->setEnabled(false);
    pathForm->addRow(pathNote);
    m_pages->addWidget(valuePage);
    m_pages->addWidget(pathPage);
    connect(m_mode, &QComboBox::currentIndexChanged, m_pages, &QStackedWidget::setCurrentIndex);

    m_selectionOnly->setObjectName(QStringLiteral("valueSearchSelection"));
    m_find->setObjectName(QStringLiteral("valueSearchFind"));
    m_find->setDefault(true);
    connect(m_find, &QPushButton::clicked, this, [this] {
        if (m_searching)
            cancel();
        else
            search();
    });
    connect(m_value, &QLineEdit::returnPressed, this, &ValueSearchPanel::search);
    connect(m_path, &QLineEdit::returnPressed, this, &ValueSearchPanel::search);

    m_summary->setObjectName(QStringLiteral("valueSearchSummary"));
    m_summary->setWordWrap(true);
    m_results->setObjectName(QStringLiteral("valueSearchResults"));
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setHeaderLabels({tr("Offset"), tr("Value"), tr("Path")});
    m_results->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    connect(m_results, &QTreeWidget::itemActivated, this, &ValueSearchPanel::activate);

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_selectionOnly);
    buttons->addStretch();
    buttons->addWidget(m_find);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_mode);
    layout->addWidget(m_pages);
    layout->addLayout(buttons);
    layout->addWidget(m_summary);
    layout->addWidget(m_results, 1);
}

ValueSearchPanel::~ValueSearchPanel()
{
    cancel();
}

void ValueSearchPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    cancel();
    m_view = view;
    m_results->clear();
    m_summary->clear();
}

void ValueSearchPanel::setMode(Mode mode)
{
    m_mode->setCurrentIndex(m_mode->findData(int(mode)));
    (mode == Mode::Value ? m_value : m_path)->setFocus();
}

void ValueSearchPanel::cancel()
{
    if (m_cancel)
        *m_cancel = true;
    m_cancel.reset();
    ++m_generation;
    m_searching = false;
    m_find->setText(tr("&Find"));
}

ValueSearch::Query ValueSearchPanel::queryFromFields() const
{
    ValueSearch::Query query;
    query.kind = ValueSearch::Kind(m_kind->currentData().toInt());
    query.size = m_size->currentData().toInt();
    query.bigEndian = m_order->currentData().toBool();
    query.aligned = m_aligned->isChecked();
    return query;
}

void ValueSearchPanel::search()
{
    cancel();
    m_results->clear();
    if (!m_view) {
        m_summary->setText(tr("No document."));
        emit finished();
        return;
    }
    const Document *document = m_view->document();
    qint64 from = 0;
    qint64 to = document->size();
    if (m_selectionOnly->isChecked() && m_view->hasSelection()) {
        from = m_view->selectionStart();
        to = m_view->selectionEnd();
    }
    const Mode mode = Mode(m_mode->currentData().toInt());
    QString error;
    std::optional<ValueSearch::Query> query;
    std::optional<ValuePath::Query> path;
    std::shared_ptr<const BinaryStructure> structure;
    if (mode == Mode::Value) {
        query = ValueSearch::parse(m_value->text(), queryFromFields(), &error);
    } else {
        path = ValuePath::parse(m_path->text().trimmed(), &error);
        const DocumentPage *page = DocumentPage::of(m_view);
        const BinaryAnalysis *analysis = page ? page->binary() : nullptr;
        structure = analysis ? analysis->structure() : nullptr;
        if (path && (!structure || structure->regions.empty()))
            error = tr("The file has no known parts: apply a structure or template first (View > Apply Structure / Template...).");
    }
    if (!error.isEmpty() || (!query && !path)) {
        m_summary->setText(error);
        emit finished();
        return;
    }
    m_searching = true;
    m_find->setText(tr("&Stop"));
    m_summary->setText(tr("Searching..."));
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 generation = m_generation;
    QPointer<ValueSearchPanel> self(this);
    QThreadPool::globalInstance()->start([self, generation, cancel = m_cancel, snapshot = document->snapshot(), from, to, query, path,
                                          structure] {
        auto found = std::make_shared<std::vector<Found>>();
        bool truncated = false;
        if (query) {
            const ValueSearch::Result result = ValueSearch::find(
                [&snapshot](qint64 offset, qint64 length) { return snapshot.read(offset, length); }, from, to, *query, *cancel);
            truncated = result.truncated;
            found->reserve(result.hits.size());
            for (const ValueSearch::Hit &hit : result.hits)
                found->push_back({hit.offset, query->size, hit.value, {}});
        } else {
            std::stop_source stop;
            for (const BinaryQuery::Match &match : BinaryQuery::run(*structure, *path, stop.get_token())) {
                if (*cancel)
                    break;
                if (match.end <= from || match.start >= to)
                    continue;
                const BinaryRegion &region = structure->regions[size_t(match.region)];
                found->push_back({match.start, match.end - match.start, region.field ? region.value : region.type,
                                  BinaryQuery::pathOf(*structure, match.region)});
            }
        }
        QMetaObject::invokeMethod(qApp, [self, generation, found, truncated, pathMode = bool(path)] {
            if (!self || generation != self->m_generation)
                return;
            self->m_searching = false;
            self->m_cancel.reset();
            self->m_find->setText(tr("&Find"));
            self->m_results->setColumnHidden(PathColumn, !pathMode);
            QList<QTreeWidgetItem *> items;
            const int shown = int(std::min<size_t>(found->size(), kMaxShown));
            items.reserve(shown);
            for (int k = 0; k < shown; ++k) {
                const Found &f = (*found)[size_t(k)];
                auto *item = new QTreeWidgetItem({offsetText(f.offset), f.value, f.path});
                item->setData(OffsetColumn, kOffsetRole, f.offset);
                item->setData(OffsetColumn, kLengthRole, f.length);
                items << item;
            }
            self->m_results->addTopLevelItems(items);
            QString text = found->empty() ? tr("Nothing found.") : tr("%n found", nullptr, int(found->size()));
            if (truncated)
                text += tr(" (stopped at %L1)").arg(found->size());
            if (int(found->size()) > shown)
                text += tr("; the first %L1 are listed").arg(shown);
            self->m_summary->setText(text);
            if (!items.isEmpty())
                self->m_results->setCurrentItem(items.front());
            emit self->finished();
        });
    });
}

void ValueSearchPanel::activate(QTreeWidgetItem *item)
{
    if (!item)
        return;
    emit jumpRequested(item->data(OffsetColumn, kOffsetRole).toLongLong(), item->data(OffsetColumn, kLengthRole).toLongLong());
}

} // namespace wplus
