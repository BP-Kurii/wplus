// Keyboard shortcuts: the commands of the menu bar, the user's shortcuts and
// the preferences page.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PreferencesDialog.h"
#include "app/ShortcutMap.h"
#include "editor/FormatRegistry.h"

#include <QAction>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

void unnamed(const QMenu *menu, const QString &path, QStringList &out)
{
    if (menu->property("wplusDynamicMenu").toBool())
        return;
    for (QAction *action : menu->actions()) {
        if (action->isSeparator())
            continue;
        const QString here = path + QStringLiteral(" › ") + ShortcutMap::displayText(action->text());
        if (action->menu())
            unnamed(action->menu(), here, out);
        else if (action->objectName().isEmpty())
            out << here;
    }
}

QAction *command(const MainWindow &window, const QString &id)
{
    for (const ShortcutMap::Command &command : ShortcutMap::commands(window.menuBar())) {
        if (command.id == id)
            return command.action;
    }
    return nullptr;
}

struct Window
{
    QTemporaryDir dir;
    std::unique_ptr<AppSettings> settings;
    std::unique_ptr<MainWindow> window;

    explicit Window(const QMap<QString, QString> &shortcuts = {})
    {
        settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings->values();
        values.shortcuts = shortcuts;
        settings->setValues(values);
        window = std::make_unique<MainWindow>(settings.get());
    }
    QAction *action(const QString &id) const { return command(*window, id); }
};

} // namespace

class TestShortcuts : public QObject
{
    Q_OBJECT

private slots:
    // Every command in a menu has an object name: its id for the shortcuts. Without one a
    // command could not get a shortcut of the user's.
    void everyCommandHasAnId()
    {
        Window w;
        QStringList missing;
        for (QAction *action : w.window->menuBar()->actions()) {
            if (action->menu())
                unnamed(action->menu(), ShortcutMap::displayText(action->text()), missing);
        }
        if (!missing.isEmpty())
            qWarning().noquote() << "Commands without an object name:\n" + missing.join(QLatin1Char('\n'));
        QVERIFY(missing.isEmpty());
        QVERIFY(w.action(QStringLiteral("copy")));
        QVERIFY(w.action(QStringLiteral("plugin:org.wplus.checksums:open"))); // plugins: their id and the command's
    }

    // Two commands with the same key: Qt runs neither. No default may clash, neither between
    // the window's commands nor with the commands of any format (Markdown's Ctrl+K is Link).
    void defaultShortcutsDoNotClash()
    {
        Window w;
        // Pairs that are never enabled together: Alt+Left/Right navigate in document
        // tabs and copy in compare tabs.
        const QSet<QString> exclusive{QStringLiteral("navigateBack|copyToLeft"), QStringLiteral("navigateForward|copyToRight")};
        QHash<QKeySequence, QString> owner;
        QHash<QKeySequence, QString> ownerId;
        QStringList clashes;
        for (const ShortcutMap::Command &command : ShortcutMap::commands(w.window->menuBar())) {
            for (const QKeySequence &key : command.defaults) {
                if (key.isEmpty())
                    continue;
                if (owner.contains(key) && !exclusive.contains(ownerId[key] + QLatin1Char('|') + command.id)
                    && !exclusive.contains(command.id + QLatin1Char('|') + ownerId[key]))
                    clashes << key.toString() + ": " + owner[key] + " / " + command.path;
                owner.insert(key, command.path);
                ownerId.insert(key, command.id);
            }
        }
        for (FormatPlugin *format : w.window->formats()->formats()) {
            for (const FormatCommand &command : format->commands()) {
                const QKeySequence key = QKeySequence::fromString(command.shortcut, QKeySequence::PortableText);
                if (!key.isEmpty() && owner.contains(key) && !owner[key].startsWith(QStringLiteral("format ")))
                    clashes << key.toString() + ": " + owner[key] + " / " + format->formatId() + " " + command.id;
            }
        }
        if (!clashes.isEmpty())
            qWarning().noquote() << clashes.join(QLatin1Char('\n'));
        QVERIFY(clashes.isEmpty());
    }

    void displayText()
    {
        QCOMPARE(ShortcutMap::displayText(QStringLiteral("Save &As...")), QStringLiteral("Save As..."));
        QCOMPARE(ShortcutMap::displayText(QStringLiteral("Tom && Jerry\tCtrl+T")), QStringLiteral("Tom & Jerry"));
    }

    void customShortcutsAreApplied()
    {
        Window w({{QStringLiteral("copy"), QStringLiteral("Ctrl+K")}, {QStringLiteral("cut"), QString()}});
        QCOMPARE(w.action("copy")->shortcut(), QKeySequence(QStringLiteral("Ctrl+K")));
        QVERIFY(w.action("cut")->shortcuts().isEmpty());
        QCOMPARE(w.action("paste")->shortcut(), QKeySequence(QKeySequence::Paste)); // untouched

        // Back to the defaults.
        AppSettingsValues values = w.settings->values();
        values.shortcuts.clear();
        w.settings->setValues(values);
        QCOMPARE(w.action("copy")->shortcut(), QKeySequence(QKeySequence::Copy));
        QCOMPARE(w.action("cut")->shortcut(), QKeySequence(QKeySequence::Cut));
    }

    // A command that appears later (a format's, an API request, a plugin's) gets its shortcut.
    void laterCommandsGetTheirShortcut()
    {
        Window w({{QStringLiteral("late"), QStringLiteral("Ctrl+Alt+L")}});
        QMenu *tools = w.window->menuBar()->findChild<QMenu *>(QStringLiteral("toolsMenu"));
        QVERIFY(tools);
        auto *late = new QAction(QStringLiteral("Late"), tools);
        late->setObjectName(QStringLiteral("late"));
        late->setShortcut(QKeySequence(QStringLiteral("F9")));
        tools->addAction(late);
        QTRY_COMPARE(late->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+L")));
        QCOMPARE(ShortcutMap::defaultsOf(late), QList<QKeySequence>{QKeySequence(QStringLiteral("F9"))});
    }

    // Plugins' shortcuts without a menu entry (addShortcut, 1.21): actions of the window with
    // a path; listed, and they get the user's shortcut when they appear.
    void shortcutsWithoutAMenu()
    {
        Window w({{QStringLiteral("plugin:x:lower"), QStringLiteral("Ctrl+Alt+K")}});
        auto *action = new QAction(QStringLiteral("Lower Case"), w.window.get());
        action->setObjectName(QStringLiteral("plugin:x:lower"));
        action->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+Shift+L")));
        action->setProperty("wplusShortcutPath", QStringList{QStringLiteral("&Plugins"), QStringLiteral("Sample"),
                                                             QStringLiteral("Lower Case")});
        w.window->addAction(action);
        QTRY_COMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+K")));
        const auto commands = ShortcutMap::commands(w.window->menuBar());
        const auto it = std::find_if(commands.begin(), commands.end(),
                                     [](const ShortcutMap::Command &c) { return c.id == "plugin:x:lower"; });
        QVERIFY(it != commands.end());
        QCOMPARE(it->path, QStringLiteral("Plugins › Sample › Lower Case"));
        QCOMPARE(it->defaults, QList<QKeySequence>{QKeySequence(QStringLiteral("Ctrl+Alt+Shift+L"))});
    }

    void shortcutsAreSaved()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("settings.ini");
        const QMap<QString, QString> shortcuts{{QStringLiteral("plugin:org.wplus.checksums:open"), QStringLiteral("Ctrl+Shift+K")},
                                               {QStringLiteral("format:md.bold"), QString()}};
        {
            AppSettings settings(std::make_unique<QSettings>(path, QSettings::IniFormat));
            AppSettingsValues values = settings.values();
            values.shortcuts = shortcuts;
            settings.setValues(values);
        }
        AppSettings again(std::make_unique<QSettings>(path, QSettings::IniFormat));
        QCOMPARE(again.values().shortcuts, shortcuts);
    }

    // The preferences page: pick a command, press keys; a key another command has moves.
    void preferencesPage()
    {
        Window w;
        PreferencesDialog dialog(w.settings.get());
        addDefaultPreferencesPages(dialog, nullptr, w.window->menuBar());
        dialog.showPage({PreferencesDialog::tr("Keyboard Shortcuts")});
        auto *list = dialog.findChild<QTreeWidget *>(QStringLiteral("shortcutList"));
        auto *key = dialog.findChild<QKeySequenceEdit *>(QStringLiteral("shortcutKey"));
        auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("shortcutFilter"));
        auto *note = dialog.findChild<QLabel *>(QStringLiteral("shortcutNote"));
        QVERIFY(list && key && filter && note);

        const auto itemOf = [list](const QString &id) -> QTreeWidgetItem * {
            for (int i = 0; i < list->topLevelItemCount(); ++i) {
                if (list->topLevelItem(i)->toolTip(0) == id)
                    return list->topLevelItem(i);
            }
            return nullptr;
        };
        QVERIFY(itemOf("copy"));
        QCOMPARE(itemOf("replace")->text(1), QKeySequence(QStringLiteral("Ctrl+H")).toString(QKeySequence::NativeText));

        // Filter by a key.
        filter->setText(QKeySequence(QStringLiteral("Ctrl+H")).toString(QKeySequence::NativeText));
        QVERIFY(!itemOf("replace")->isHidden());
        QVERIFY(itemOf("copy")->isHidden());
        filter->clear();

        // Copy gets Ctrl+X: Cut loses it.
        list->setCurrentItem(itemOf("copy"));
        QTest::keyClick(key, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(itemOf("copy")->text(1), QKeySequence(QStringLiteral("Ctrl+X")).toString(QKeySequence::NativeText));
        QCOMPARE(itemOf("cut")->text(1), QString());
        QVERIFY(note->text().contains(QStringLiteral("Cut")));
        QVERIFY(itemOf("copy")->font(0).bold()); // changed

        dialog.apply();
        const QMap<QString, QString> expected{{QStringLiteral("copy"), QStringLiteral("Ctrl+X")},
                                              {QStringLiteral("cut"), QString()}};
        QCOMPARE(w.settings->values().shortcuts, expected);
        QCOMPARE(w.action("copy")->shortcut(), QKeySequence(QStringLiteral("Ctrl+X")));

        // Reset all: the defaults again.
        dialog.findChild<QPushButton *>(QStringLiteral("shortcutResetAll"))->click();
        dialog.apply();
        QVERIFY(w.settings->values().shortcuts.isEmpty());
        QCOMPARE(w.action("cut")->shortcut(), QKeySequence(QKeySequence::Cut));
    }
};

QTEST_MAIN(TestShortcuts)
#include "tst_shortcuts.moc"
