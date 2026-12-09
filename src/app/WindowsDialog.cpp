#include "WindowsDialog.h"

#include "DocumentTabs.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

enum Column { NameColumn, PathColumn, TypeColumn, StateColumn };
constexpr int kPageRole = Qt::UserRole + 1;

} // namespace

WindowsDialog::WindowsDialog(DocumentTabs *tabs, QWidget *parent)
    : QDialog(parent)
    , m_tabs(tabs)
    , m_filter(new QLineEdit(this))
    , m_list(new QTreeWidget(this))
{
    setWindowTitle(tr("Windows"));
    m_filter->setPlaceholderText(tr("Filter by name or path"));
    m_filter->setClearButtonEnabled(true);
    m_list->setHeaderLabels({tr("Name"), tr("Path"), tr("Type"), tr("State")});
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(-1, Qt::AscendingOrder); // tab order until a header is clicked
    m_list->setAllColumnsShowFocus(true);
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(PathColumn, QHeaderView::Stretch);

    auto *buttons = new QDialogButtonBox(this);
    m_activate = buttons->addButton(tr("&Activate"), QDialogButtonBox::AcceptRole);
    m_close = buttons->addButton(tr("&Close Documents"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    m_activate->setDefault(true);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_filter);
    layout->addWidget(m_list);
    layout->addWidget(buttons);
    resize(760, 460);

    connect(m_filter, &QLineEdit::textChanged, this, &WindowsDialog::applyFilter);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &WindowsDialog::updateButtons);
    connect(m_list, &QTreeWidget::itemActivated, this, &WindowsDialog::activateSelected);
    connect(m_activate, &QPushButton::clicked, this, &WindowsDialog::activateSelected);
    connect(m_close, &QPushButton::clicked, this, [this] {
        emit closeRequested(selectedPages());
        refresh();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    // Arrow keys in the filter move through the list.
    m_filter->installEventFilter(this);
    refresh();
    m_filter->setFocus();
}

void WindowsDialog::refresh()
{
    m_list->clear();
    QTreeWidgetItem *current = nullptr;
    for (int i = 0; i < m_tabs->count(); ++i) {
        const DocumentTabInfo tab = m_tabs->info(i);
        QStringList state;
        if (tab.pinned)
            state << tr("pinned");
        if (tab.modified)
            state << tr("unsaved");
        if (tab.readOnly)
            state << tr("read-only");
        if (tab.changedOutside)
            state << tr("changed by another program");
        const QString name = m_tabs->tabText(i);
        auto *item = new QTreeWidgetItem(m_list, {name, tab.path, QFileInfo(name).suffix().toLower(), state.join(QStringLiteral(", "))});
        item->setData(NameColumn, kPageRole, QVariant::fromValue<QObject *>(m_tabs->widget(i)));
        item->setToolTip(PathColumn, tab.path);
        if (i == m_tabs->currentIndex())
            current = item;
    }
    for (int column = 0; column < m_list->columnCount(); ++column) {
        if (column != PathColumn)
            m_list->resizeColumnToContents(column);
    }
    applyFilter();
    if (current && !current->isHidden())
        m_list->setCurrentItem(current);
    updateButtons();
}

void WindowsDialog::applyFilter()
{
    const QString text = m_filter->text().trimmed();
    QTreeWidgetItem *firstVisible = nullptr;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_list->topLevelItem(i);
        const bool match = text.isEmpty() || item->text(NameColumn).contains(text, Qt::CaseInsensitive)
                           || item->text(PathColumn).contains(text, Qt::CaseInsensitive);
        item->setHidden(!match);
        if (match && !firstVisible)
            firstVisible = item;
    }
    const QTreeWidgetItem *current = m_list->currentItem();
    if ((!current || current->isHidden()) && firstVisible)
        m_list->setCurrentItem(firstVisible);
    updateButtons();
}

QList<QWidget *> WindowsDialog::selectedPages() const
{
    QList<QWidget *> pages;
    for (const QTreeWidgetItem *item : m_list->selectedItems()) {
        if (!item->isHidden())
            pages << qobject_cast<QWidget *>(item->data(NameColumn, kPageRole).value<QObject *>());
    }
    return pages;
}

void WindowsDialog::activateSelected()
{
    const QList<QWidget *> pages = selectedPages();
    if (pages.isEmpty() || m_tabs->indexOf(pages.first()) < 0)
        return;
    m_tabs->setCurrentWidget(pages.first());
    accept();
}

bool WindowsDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
            QKeyEvent copy(QEvent::KeyPress, key, static_cast<QKeyEvent *>(event)->modifiers());
            QCoreApplication::sendEvent(m_list, &copy);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void WindowsDialog::updateButtons()
{
    const int selected = int(selectedPages().size());
    m_activate->setEnabled(selected == 1);
    m_close->setEnabled(selected > 0);
}

} // namespace wplus
