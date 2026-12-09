#pragma once

// A plugin's page in Preferences > Plugins, header-only for the built-in plugins: the
// plugin fills the widget and says what Apply does.

#include <wplus/PluginApi.h>

#include <QCoreApplication>
#include <QWidget>

#include <functional>

namespace wplus {

class SimpleSettingsPage : public QWidget, public PluginSettingsPage
{
public:
    explicit SimpleSettingsPage(QWidget *parent) : QWidget(parent) {}
    QWidget *widget() override { return this; }
    void apply() override
    {
        if (m_apply)
            m_apply();
    }
    void onApply(std::function<void()> apply) { m_apply = std::move(apply); }

private:
    std::function<void()> m_apply;
};

} // namespace wplus

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

namespace wplus {

// A page with a list of formats or languages to switch on and off: checked ones are
// used. `folderButton` opens the folder of the user's own descriptions; `apply` gets the ids
// that are switched off.
struct ListedEntry
{
    QString id;
    QString name;
    QString detail; // e.g. the file extensions and where the description comes from
};
inline SimpleSettingsPage *makeEntryListPage(QWidget *parent, const QString &intro, const std::vector<ListedEntry> &entries,
                                            const QSet<QString> &disabled, const QString &folderButtonText,
                                            std::function<void()> openFolder, std::function<void(const QStringList &)> apply)
{
    auto *page = new SimpleSettingsPage(parent);
    auto *text = new QLabel(intro, page);
    text->setWordWrap(true);
    auto *list = new QListWidget(page);
    list->setObjectName(QStringLiteral("pluginEntries"));
    for (const ListedEntry &entry : entries) {
        auto *item = new QListWidgetItem(entry.detail.isEmpty() ? entry.name : entry.name + QStringLiteral("  —  ") + entry.detail, list);
        item->setData(Qt::UserRole, entry.id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(disabled.contains(entry.id) ? Qt::Unchecked : Qt::Checked);
        item->setToolTip(entry.detail);
    }
    auto *all = new QPushButton(QCoreApplication::translate("wplus::SimpleSettingsPage", "All On"), page);
    auto *none = new QPushButton(QCoreApplication::translate("wplus::SimpleSettingsPage", "All Off"), page);
    QObject::connect(all, &QPushButton::clicked, list, [list] {
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setCheckState(Qt::Checked);
    });
    QObject::connect(none, &QPushButton::clicked, list, [list] {
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setCheckState(Qt::Unchecked);
    });
    auto *folder = new QPushButton(folderButtonText, page);
    QObject::connect(folder, &QPushButton::clicked, page, [openFolder] { openFolder(); });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(all);
    buttons->addWidget(none);
    buttons->addStretch();
    buttons->addWidget(folder);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(text);
    layout->addWidget(list, 1);
    layout->addLayout(buttons);
    page->onApply([list, apply] {
        QStringList off;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() != Qt::Checked)
                off << list->item(i)->data(Qt::UserRole).toString();
        apply(off);
    });
    return page;
}

} // namespace wplus
