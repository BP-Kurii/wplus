#pragma once

#include "AppSettings.h"
#include "PluginManager.h"

#include <QDialog>
#include <QStringList>
#include <QWidget>

#include <vector>

class QLabel;
class QMenuBar;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

// One page of the preferences dialog. It reads its controls from the settings
// and writes them back; it never applies anything itself.
class PreferencesPage : public QWidget
{
    Q_OBJECT

public:
    using QWidget::QWidget;
    virtual void load(const AppSettingsValues &values) = 0;
    virtual void store(AppSettingsValues &values) const = 0;
};

// Preferences window: a category tree on the left, the selected page on the
// right. Pages are added under a category path such as {"View", "Editor"},
// so new categories and sub-pages (themes, languages, plugins, ...) can be
// added without changing the dialog.
class PreferencesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PreferencesDialog(AppSettings *settings, QWidget *parent = nullptr);

    void addPage(const QStringList &path, PreferencesPage *page);
    void showPage(const QStringList &path);
    QTreeWidget *categoryTree() const { return m_tree; }
    AppSettings *settings() const { return m_settings; }

    // Writes all pages into the settings.
    void apply();
    // Reads the settings into all pages again (after a profile was loaded); unapplied changes are dropped.
    void reload();

private:
    QTreeWidgetItem *itemFor(const QStringList &path, bool create);

    AppSettings *m_settings;
    QTreeWidget *m_tree;
    QStackedWidget *m_pages;
    QLabel *m_title;
    std::vector<PreferencesPage *> m_pageList;
};

// Adds the built-in pages: General, Toolbar, Appearance, Plugins, Formatting, View, Performance.
// With a plugin manager, the Plugins page lists them (to enable/disable, install, remove) and
// every active plugin with settings gets a sub-page "Plugins / <name>".
// With the window's menu bar, the Keyboard Shortcuts page lists its commands.
void addDefaultPreferencesPages(PreferencesDialog &dialog, PluginManager *plugins = nullptr,
                                const QMenuBar *menus = nullptr);

} // namespace wplus
