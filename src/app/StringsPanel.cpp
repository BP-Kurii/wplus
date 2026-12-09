#include "StringsPanel.h"

#include "core/Document.h"
#include "editor/EditorView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr qint64 kMaxResults = 1000000;

QString hex(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

} // namespace

void StringsModel::clear(std::optional<ExecutableMap> map)
{
    beginResetModel();
    m_strings.clear();
    m_strings.shrink_to_fit();
    m_map = std::move(map);
    endResetModel();
}

void StringsModel::append(QList<FoundString> &&strings)
{
    if (strings.isEmpty())
        return;
    const int first = int(m_strings.size());
    beginInsertRows({}, first, first + int(strings.size()) - 1);
    for (FoundString &s : strings)
        m_strings.push_back(std::move(s));
    endInsertRows();
}

int StringsModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_strings.size());
}

int StringsModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant StringsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= int(m_strings.size()))
        return {};
    const FoundString &s = m_strings[size_t(index.row())];
    if (role == Qt::UserRole) { // for sorting
        switch (index.column()) {
        case Offset:
        case Address:
            return s.offset;
        case Type:
            return s.utf16;
        case Text:
            return s.text;
        }
        return {};
    }
    if (role == Qt::ToolTipRole && index.column() == Text)
        return s.text.size() > 80 ? s.text : QVariant();
    if (role == Qt::TextAlignmentRole && (index.column() == Offset || index.column() == Address))
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    if (role != Qt::DisplayRole)
        return {};
    switch (index.column()) {
    case Offset:
        return hex(quint64(s.offset));
    case Address: {
        if (!m_map)
            return {};
        const ExecutableMap::Address a = m_map->addressOf(s.offset);
        return a.address ? QStringLiteral("%1 %2").arg(hex(*a.address), a.region) : QString();
    }
    case Type:
        return s.utf16 ? QStringLiteral("UTF-16") : QStringLiteral("ASCII");
    case Text:
        return s.text;
    }
    return {};
}

QVariant StringsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Offset:
        return StringsPanel::tr("Offset");
    case Address:
        return StringsPanel::tr("Address");
    case Type:
        return StringsPanel::tr("Type");
    case Text:
        return StringsPanel::tr("Text");
    }
    return {};
}

StringsPanel::StringsPanel(QWidget *parent)
    : QWidget(parent)
    , m_minLength(new QSpinBox(this))
    , m_kinds(new QComboBox(this))
    , m_filter(new QLineEdit(this))
    , m_summary(new QLabel(this))
    , m_list(new QTreeView(this))
    , m_model(new StringsModel(this))
    , m_proxy(new QSortFilterProxyModel(this))
{
    m_minLength->setObjectName(QStringLiteral("stringsMinLength"));
    m_kinds->setObjectName(QStringLiteral("stringsKinds"));
    m_filter->setObjectName(QStringLiteral("stringsFilter"));
    m_summary->setObjectName(QStringLiteral("stringsSummary"));
    m_list->setObjectName(QStringLiteral("stringsList"));

    m_minLength->setRange(2, 100);
    m_minLength->setValue(4);
    m_minLength->setPrefix(tr("min. "));
    m_minLength->setToolTip(tr("The fewest characters a string has"));
    m_kinds->addItem(tr("ASCII and UTF-16"));
    m_kinds->addItem(tr("ASCII"));
    m_kinds->addItem(tr("UTF-16"));
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    auto *refresh = new QToolButton(this);
    refresh->setObjectName(QStringLiteral("stringsRefresh"));
    refresh->setText(tr("Refresh"));
    refresh->setToolTip(tr("Search the document again (after changes)"));

    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(Qt::UserRole);
    m_proxy->setFilterKeyColumn(StringsModel::Text);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_list->setModel(m_proxy);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true); // millions of rows
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(StringsModel::Offset, Qt::AscendingOrder);
    m_list->setAllColumnsShowFocus(true);
    m_list->header()->setStretchLastSection(true);
    QFont fixed(QStringLiteral("monospace"));
    fixed.setStyleHint(QFont::TypeWriter);
    m_list->setFont(fixed);

    auto *options = new QHBoxLayout;
    options->setContentsMargins(0, 0, 0, 0);
    options->addWidget(m_minLength);
    options->addWidget(m_kinds);
    options->addWidget(m_filter, 1);
    options->addWidget(refresh);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(options);
    layout->addWidget(m_summary);
    layout->addWidget(m_list, 1);

    connect(m_minLength, &QSpinBox::valueChanged, this, &StringsPanel::refresh);
    connect(m_kinds, &QComboBox::currentIndexChanged, this, &StringsPanel::refresh);
    connect(refresh, &QToolButton::clicked, this, &StringsPanel::refresh);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_proxy->setFilterFixedString(text);
        updateSummary();
    });
    connect(m_list, &QTreeView::activated, this, &StringsPanel::activate);
    connect(m_list, &QTreeView::doubleClicked, this, &StringsPanel::activate);
    updateSummary();
}

StringsPanel::~StringsPanel()
{
    cancel();
}

void StringsPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    m_view = view;
    refresh();
}

void StringsPanel::cancel()
{
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    m_scanning = false;
}

void StringsPanel::refresh()
{
    cancel();
    ++m_generation;
    m_limited = false;
    if (!m_view) {
        m_model->clear(std::nullopt);
        updateSummary();
        return;
    }
    const Document *document = m_view->document();
    m_model->clear(readExecutableMap(
        [document](qint64 at, qint64 length) {
            return at < 0 || at >= document->size() || length <= 0
                ? QByteArray() : document->read(at, std::min(length, document->size() - at));
        },
        document->size()));
    StringScanOptions options;
    options.minLength = m_minLength->value();
    options.ascii = m_kinds->currentIndex() != 2;
    options.utf16 = m_kinds->currentIndex() != 1;
    options.maxResults = kMaxResults;
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    m_scanning = true;
    updateSummary();
    QPointer<StringsPanel> receiver(this);
    const quint64 generation = m_generation;
    QThreadPool::globalInstance()->start([text = document->snapshot(), options, cancelled = m_cancelled, receiver, generation] {
        const auto post = [&](auto &&apply) {
            QMetaObject::invokeMethod(qApp, [receiver, generation, apply = std::move(apply)]() mutable {
                if (receiver && receiver->m_generation == generation)
                    apply(*receiver);
            });
        };
        const bool finished = scanStrings(text, options, cancelled.get(), [&](QList<FoundString> &&batch) {
            post([batch = std::move(batch)](StringsPanel &panel) mutable {
                panel.m_model->append(std::move(batch));
                panel.updateSummary();
            });
        });
        if (finished)
            post([](StringsPanel &panel) {
                panel.m_scanning = false;
                panel.m_limited = panel.m_model->rowCount() >= kMaxResults;
                panel.updateSummary();
            });
    });
}

void StringsPanel::updateSummary()
{
    const QLocale locale;
    const int all = m_model->rowCount();
    const int shown = m_proxy->rowCount();
    QString text = !m_view ? tr("No document")
                   : shown == all ? tr("%n string(s)", nullptr, all)
                                  : tr("%1 of %2 strings").arg(locale.toString(shown), locale.toString(all));
    if (m_scanning)
        text += QLatin1Char(' ') + tr("(searching…)");
    else if (m_limited)
        text += QLatin1Char(' ') + tr("(stopped at %1)").arg(locale.toString(kMaxResults));
    m_summary->setText(text);
}

void StringsPanel::activate(const QModelIndex &index)
{
    if (!index.isValid())
        return;
    const FoundString &s = m_model->at(m_proxy->mapToSource(index).row());
    emit jumpRequested(s.offset, s.length);
}

} // namespace wplus
