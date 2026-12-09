#include "PreferencesDialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {
constexpr int kPageIndexRole = Qt::UserRole + 1;
}

PreferencesDialog::PreferencesDialog(AppSettings *settings, QWidget *parent)
    : QDialog(parent)
    , m_settings(settings)
    , m_tree(new QTreeWidget(this))
    , m_pages(new QStackedWidget(this))
    , m_title(new QLabel(this))
{
    setWindowTitle(tr("Preferences"));
    resize(820, 560);

    m_tree->setHeaderHidden(true);
    m_tree->setMinimumWidth(180);
    m_tree->setObjectName(QStringLiteral("categoryTree"));

    QFont titleFont = m_title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.3);
    titleFont.setBold(true);
    m_title->setFont(titleFont);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(12, 0, 0, 0);
    rightLayout->addWidget(m_title);
    rightLayout->addWidget(m_pages, 1);

    auto *splitter = new QSplitter(this);
    splitter->addWidget(m_tree);
    splitter->addWidget(right);
    splitter->setStretchFactor(1, 1);
    splitter->setChildrenCollapsible(false);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        apply();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PreferencesDialog::apply);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addWidget(buttons);

    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        // A category without its own page shows its first sub-page.
        QTreeWidgetItem *target = item;
        while (!target->data(0, kPageIndexRole).isValid() && target->childCount() > 0)
            target = target->child(0);
        if (const QVariant index = target->data(0, kPageIndexRole); index.isValid())
            m_pages->setCurrentIndex(index.toInt());
        m_title->setText(item->text(0));
    });
}

QTreeWidgetItem *PreferencesDialog::itemFor(const QStringList &path, bool create)
{
    QTreeWidgetItem *parent = nullptr;
    QTreeWidgetItem *item = nullptr;
    for (const QString &name : path) {
        item = nullptr;
        const int count = parent ? parent->childCount() : m_tree->topLevelItemCount();
        for (int i = 0; i < count && !item; ++i) {
            QTreeWidgetItem *candidate = parent ? parent->child(i) : m_tree->topLevelItem(i);
            if (candidate->text(0) == name)
                item = candidate;
        }
        if (!item) {
            if (!create)
                return nullptr;
            item = parent ? new QTreeWidgetItem(parent, {name}) : new QTreeWidgetItem(m_tree, {name});
            item->setExpanded(true);
        }
        parent = item;
    }
    return item;
}

void PreferencesDialog::addPage(const QStringList &path, PreferencesPage *page)
{
    QTreeWidgetItem *item = itemFor(path, true);
    // Scrolled when the window is lower than the page: never squeezed below its size (parts
    // drawn over each other, e.g. the buttons over the spelling languages).
    auto *scroll = new QScrollArea(m_pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(page);
    item->setData(0, kPageIndexRole, m_pages->addWidget(scroll));
    m_pageList.push_back(page);
    page->load(m_settings->values());
    if (!m_tree->currentItem())
        m_tree->setCurrentItem(item);
}

void PreferencesDialog::showPage(const QStringList &path)
{
    if (QTreeWidgetItem *item = itemFor(path, false))
        m_tree->setCurrentItem(item);
}

void PreferencesDialog::apply()
{
    AppSettingsValues values = m_settings->values();
    for (const PreferencesPage *page : m_pageList)
        page->store(values);
    m_settings->setValues(values);
}

void PreferencesDialog::reload()
{
    const AppSettingsValues values = m_settings->values();
    for (PreferencesPage *page : m_pageList)
        page->load(values);
}

} // namespace wplus
