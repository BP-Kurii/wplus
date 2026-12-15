#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/FindDialog.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "app/PreferencesDialog.h"
#include "app/SearchController.h"
#include "app/ShortcutMap.h"
#include "app/Translations.h"
#include "core/Document.h"
#include "editor/DisplayFilterSet.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "plugins/BadWordFilterPlugin.h"
#include "plugins/ConverterPlugin.h"

#include <QAction>
#include <QApplication>
#include <QMessageBox>
#include <QTimer>
#include <QSignalSpy>
#include <QComboBox>
#include <QKeyEvent>
#include <QLibrary>
#include <QTemporaryDir>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTranslator>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestPlugins : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(const QStringList &disabled = {})
    {
        const QString path = m_dir.filePath(QStringLiteral("settings%1.ini").arg(m_files++));
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(path, QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.disabledPlugins = disabled;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    EditorView *view() const { return m_window->findChild<EditorView *>(); }
    QByteArray contents() const { return view()->document()->read(0, view()->document()->size()); }
    QString open(const QByteArray &content)
    {
        const QString path = test::writeFile(m_dir, QStringLiteral("f%1.txt").arg(m_files++), content);
        m_window->openFiles({path});
        return path;
    }
    QAction *action(const char *name) const
    {
        return m_window->findChild<QAction *>(QString::fromLatin1(name));
    }
    BadWordFilterPlugin *badWord() const
    {
        // The window's plugin comes from plugins/wplus_badwordfilter: a copy of the
        // class this test links, so no dynamic_cast across the libraries; the id identifies it.
        for (Plugin *plugin : m_window->plugins()->activePlugins()) {
            if (plugin->id() == QLatin1String("org.wplus.badwordfilter"))
                return static_cast<BadWordFilterPlugin *>(plugin);
        }
        return nullptr;
    }
    void setWords(const QStringList &words, FilterStyle style)
    {
        BadWordFilterPlugin::Config config = badWord()->config();
        config.words = words;
        config.style = style;
        badWord()->setConfig(config);
    }

private slots:
    void cleanup() { m_window.reset(); }

    void aPluginThatCannotBeLoadedDoesNotHoldUpTheOthers()
    {
        // plugins start in their order once loaded; one whose library could
        // not be loaded (here: its helper DLL is missing) kept every plugin after it from starting.
        // The first test: once another test has loaded the helper, the system finds it loaded.
        QTemporaryDir plugins;
        const QDir source(QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR));
        QVERIFY(QDir(plugins.path()).mkpath(QStringLiteral("a-broken")));
        // The plugin without its helper library next to it.
        const QDir sample(source.filePath(QStringLiteral("sample")));
        const QStringList pluginFiles = sample.entryList({QStringLiteral("*sample_plugin*")}, QDir::Files);
        QString pluginFile;
        for (const QString &name : pluginFiles)
            if (QLibrary::isLibrary(name))
                pluginFile = name;
        QVERIFY(!pluginFile.isEmpty());
        QVERIFY(QFile::copy(sample.filePath(pluginFile), plugins.filePath(QStringLiteral("a-broken/") + pluginFile)));
        QVERIFY(QDir(plugins.path()).mkpath(QStringLiteral("b-compat")));
        for (const QString &name : QDir(source.filePath(QStringLiteral("compat"))).entryList(QDir::Files))
            QVERIFY(QFile::copy(source.filePath(QStringLiteral("compat/") + name), plugins.filePath(QStringLiteral("b-compat/") + name)));

        QSettings storage(m_dir.filePath("background-broken.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        QSignalSpy finished(&manager, &PluginManager::loadingFinished);
        manager.loadAll({}, {PluginManager::bundledDirectory(), plugins.path()}, PluginManager::Loading::InBackground);
        QVERIFY(finished.wait(60000));
        QVERIFY(!manager.isLoading());
        QCOMPARE(manager.activePlugins().size(), size_t(17)); // 16 bundled and the compat plugin
        bool reported = false;
        for (const PluginManager::Info &info : manager.plugins())
            reported |= info.id == QLatin1String("org.wplus.test.sample") && !info.error.isEmpty() && !info.active;
        QVERIFY(reported);
    }

    void builtinPluginsAreLoadedWithMenuEntries()
    {
        createWindow();
        QStringList loaded;
        for (const PluginManager::Info &info : m_window->plugins()->plugins()) {
            if (info.active)
                loaded << info.id;
        }
        QVERIFY(loaded.contains("org.wplus.badwordfilter"));
        QVERIFY(loaded.contains("org.wplus.converter"));
        QVERIFY(action("plugin:org.wplus.converter:asciiToHex"));
        QVERIFY(action("plugin:org.wplus.converter:hexToAscii"));
        QVERIFY(action("pluginManager"));
    }

    void disabledPluginsAreNotLoaded()
    {
        createWindow({"org.wplus.converter"});
        QVERIFY(!action("plugin:org.wplus.converter:asciiToHex"));
        for (const PluginManager::Info &info : m_window->plugins()->plugins()) {
            if (info.id == "org.wplus.converter") {
                QVERIFY(!info.active);
                QVERIFY(!info.enabled);
            }
        }
    }

    void converterTurnsBytesIntoHexAndBack()
    {
        createWindow();
        open(QByteArray("A\0B", 3));
        view()->selectAll();
        action("plugin:org.wplus.converter:asciiToHex")->trigger();
        QCOMPARE(contents(), QByteArray("410042"));
        QCOMPARE(view()->selectionEnd() - view()->selectionStart(), 6); // the new text stays selected
        action("plugin:org.wplus.converter:hexToAscii")->trigger();
        QCOMPARE(contents(), QByteArray("A\0B", 3));
        view()->undo();
        QCOMPARE(contents(), QByteArray("410042"));
    }

    void hexParsing()
    {
        QCOMPARE(ConverterPlugin::toHex(QByteArray("\0\xFF", 2)), QByteArray("00FF"));
        QCOMPARE(ConverterPlugin::toHex("nan"), QByteArray("6E616E")); // 'a' is 0x61 (decimal 97)
        QCOMPARE(ConverterPlugin::fromHex("6E616E"), std::optional<QByteArray>("nan"));
        QCOMPARE(ConverterPlugin::fromHex("00 ff\n41"), std::optional<QByteArray>(QByteArray("\0\xFF" "A", 3)));
        QVERIFY(!ConverterPlugin::fromHex("0G"));
        QVERIFY(!ConverterPlugin::fromHex("123"));
    }

    void badWordFilterCensorsOrBlacksOutOnlyTheDisplay()
    {
        createWindow();
        const QString path = open("my password is secret, Secret!\n");
        setWords({"secret", "my password"}, FilterStyle::Censor);
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("*********** is ******, ******!"));

        setWords({"secret"}, FilterStyle::Blackout);
        const QString block(6, QChar(0x2588));
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("my password is %1, %1!").arg(block));
        view()->selectAll(); // selecting does not reveal
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("my password is %1, %1!").arg(block));

        // The document and the saved file keep the real text.
        QVERIFY(view()->document()->save());
        QCOMPARE(test::readFile(path), QByteArray("my password is secret, Secret!\n"));
    }

    void wholeWordsAndCase()
    {
        createWindow();
        open("cat concat CAT\n");
        BadWordFilterPlugin::Config config = badWord()->config();
        config.words = {"cat"};
        config.wholeWords = true;
        config.matchCase = true;
        badWord()->setConfig(config);
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("*** concat CAT"));
        config.wholeWords = false;
        config.matchCase = false;
        badWord()->setConfig(config);
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("*** con*** ***"));
    }

    void holdingTheRevealKeyShowsTheRealText()
    {
        createWindow();
        open("a secret\n");
        setWords({"secret"}, FilterStyle::Censor);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier);
        QCoreApplication::sendEvent(view(), &press);
        QVERIFY(m_window->displayFilters()->isSuspended());
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("a secret"));
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_F12, Qt::NoModifier);
        QCoreApplication::sendEvent(view(), &release);
        QVERIFY(!m_window->displayFilters()->isSuspended());
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("a ******"));
    }

    // The same with a real key press in the shown window, through w+'s shortcuts (bug
    // 2026-11-17: Go To Definition had F12 too, so its shortcut took the press and nothing was
    // revealed; only in Preferences, where the window's shortcuts are off, it worked).
    void theRevealKeyWorksInTheWindow()
    {
        createWindow();
        open("a secret\n");
        setWords({"secret"}, FilterStyle::Censor);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        view()->setFocus();
        QCOMPARE(badWord()->revealAction()->shortcut(), QKeySequence(Qt::Key_F12));
        QCOMPARE(badWord()->revealAction()->objectName(), QStringLiteral("plugin:org.wplus.badwordfilter:reveal"));
        QTest::keyPress(view(), Qt::Key_F12);
        QVERIFY(m_window->displayFilters()->isSuspended());
        QTest::keyRelease(view(), Qt::Key_F12);
        QVERIFY(!m_window->displayFilters()->isSuspended());
        // A key of the user's from Keyboard Shortcuts.
        AppSettingsValues values = m_settings->values();
        values.shortcuts.insert(QStringLiteral("plugin:org.wplus.badwordfilter:reveal"), QStringLiteral("Ctrl+Shift+F9"));
        m_settings->setValues(values);
        QCOMPARE(badWord()->revealAction()->shortcut(), QKeySequence(QStringLiteral("Ctrl+Shift+F9")));
        QTest::keyPress(view(), Qt::Key_F12);
        QVERIFY(!m_window->displayFilters()->isSuspended());
        QTest::keyPress(view(), Qt::Key_F9, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(m_window->displayFilters()->isSuspended());
        QTest::keyRelease(view(), Qt::Key_F9, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(!m_window->displayFilters()->isSuspended());
    }

    // The key field on the plugin's page is the shortcut of Keyboard Shortcuts: the
    // same value on both pages, a key taken from another command, saved once.
    void theRevealKeyFieldIsTheShortcut()
    {
        createWindow();
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog, m_window->plugins(), m_window->menuBar());
        auto *field = dialog.findChild<ShortcutEdit *>("badwordRevealKey");
        QVERIFY(field);
        QVERIFY(field->isTied());
        QCOMPARE(field->keySequence(), QKeySequence(Qt::Key_F12));
        auto *list = dialog.findChild<QTreeWidget *>("shortcutList");
        const auto row = [list](const QString &id) -> QTreeWidgetItem * {
            for (int i = 0; i < list->topLevelItemCount(); ++i) {
                if (list->topLevelItem(i)->toolTip(0) == id)
                    return list->topLevelItem(i);
            }
            return nullptr;
        };
        const QString id = QStringLiteral("plugin:org.wplus.badwordfilter:reveal");
        QVERIFY(row(id));
        QCOMPARE(row(id)->text(1), QKeySequence(Qt::Key_F12).toString(QKeySequence::NativeText));
        // Ctrl+F12 belongs to Go To Definition: the field takes it, the other command loses it.
        field->setKeySequence(QKeySequence(Qt::CTRL | Qt::Key_F12));
        QCOMPARE(row(id)->text(1), QKeySequence(Qt::CTRL | Qt::Key_F12).toString(QKeySequence::NativeText));
        QVERIFY(row(QStringLiteral("goToDefinition"))->text(1).isEmpty());
        dialog.apply();
        QCOMPARE(m_settings->values().shortcuts.value(id), QStringLiteral("Ctrl+F12"));
        QCOMPARE(m_settings->values().shortcuts.value(QStringLiteral("goToDefinition")), QString());
        QVERIFY(m_settings->values().shortcuts.contains(QStringLiteral("goToDefinition")));
        QCOMPARE(badWord()->revealAction()->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_F12));
        QVERIFY(!m_settings->storage().contains("plugins/org.wplus.badwordfilter/revealKey"));

        // Without the Keyboard Shortcuts page the field saves its key itself.
        PreferencesDialog alone(m_settings.get());
        addDefaultPreferencesPages(alone, m_window->plugins());
        auto *single = alone.findChild<ShortcutEdit *>("badwordRevealKey");
        QVERIFY(single && !single->isTied());
        QCOMPARE(single->keySequence(), QKeySequence(Qt::CTRL | Qt::Key_F12));
        single->setKeySequence(QKeySequence(Qt::Key_F12)); // the default again
        alone.apply();
        QVERIFY(!m_settings->values().shortcuts.contains(id));
        QCOMPARE(badWord()->revealAction()->shortcut(), QKeySequence(Qt::Key_F12));
    }

    void hiddenTextDoesNotLeakIntoSearch()
    {
        createWindow();
        open("user: hunter2\n");
        setWords({"hunter2"}, FilterStyle::Blackout);
        view()->setSelection(6, 13); // select the hidden password
        m_window->search()->showFind();
        QVERIFY(m_window->search()->dialog()->findChild<QComboBox *>("findText")->currentText().isEmpty());
        QCOMPARE(m_window->displayFilters()->mask("pw hunter2"), QStringLiteral("pw ") + QString(7, QChar(0x2588)));
    }

    void pluginSettingsPageInPreferences()
    {
        createWindow();
        PreferencesDialog dialog(m_settings.get());
        addDefaultPreferencesPages(dialog, m_window->plugins());
        QTreeWidgetItem *plugins = dialog.categoryTree()->findItems("Plugins", Qt::MatchExactly).value(0);
        QVERIFY(plugins);
        QStringList children;
        for (int i = 0; i < plugins->childCount(); ++i)
            children << plugins->child(i)->text(0);
        QVERIFY(children.contains("BadWord Filter"));

        dialog.findChild<QPlainTextEdit *>("badwordWords")->setPlainText("alpha\nbeta");
        dialog.findChild<QRadioButton *>("badwordBlackout")->setChecked(true);
        // Disable the converter in the plugin list.
        auto *list = dialog.findChild<QTreeWidget *>("pluginList");
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == "org.wplus.converter")
                list->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
        }
        dialog.apply();
        QCOMPARE(badWord()->config().words, (QStringList{"alpha", "beta"}));
        QCOMPARE(badWord()->config().style, FilterStyle::Blackout);
        QCOMPARE(m_settings->values().disabledPlugins, QStringList{"org.wplus.converter"});
        QCOMPARE(m_settings->storage().value("plugins/org.wplus.badwordfilter/style").toString(),
                 QStringLiteral("blackout"));
    }

    // Preferences > Plugins: a plugin installed from a file (with its own libraries) into a
    // folder of its own in the user's plugin folder, started at once, removed again.
    void installAndRemoveAPlugin()
    {
        const QDir sample(QDir(QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)).filePath(QStringLiteral("sample")));
        QString pluginFile;
        for (const QString &name : sample.entryList({QStringLiteral("*sample_plugin*")}, QDir::Files))
            if (QLibrary::isLibrary(name))
                pluginFile = sample.filePath(name);
        QVERIFY(!pluginFile.isEmpty());

        // What is not a plugin is refused before anything is copied.
        const QString text = test::writeFile(m_dir, QStringLiteral("not-a-plugin.txt"), "x");
        QVERIFY(!PluginManager::inspect(text).error.isEmpty());
        const PluginManager::Package package = PluginManager::inspect(pluginFile);
        QVERIFY2(package.error.isEmpty(), qPrintable(package.error));
        QCOMPARE(package.id, QStringLiteral("org.wplus.test.sample"));
        QVERIFY2(package.companions.join(',').contains("sample_helper"), qPrintable(package.companions.join(',')));

        QTemporaryDir data;
        const QString user = PluginManager::userDirectory(data.path());
        QSettings storage(m_dir.filePath("install.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QAction *anchor = menu.addSeparator();
        PluginManager manager(storage, &filters, &formats, &menu, anchor, [] { return nullptr; }, nullptr);
        // Another plugin from elsewhere (only those in the user's folder can be removed).
        const QString compat = QDir(QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)).filePath(QStringLiteral("compat"));
        manager.loadAll({}, {compat, user});
        QString other;
        for (const PluginManager::Info &info : manager.plugins())
            other = info.id;
        QVERIFY(!other.isEmpty());
        QVERIFY(!manager.isRemovable(other, user));
        QString error;

        QVERIFY2(manager.install(package, true, user, &error), qPrintable(error));
        const QString folder = QDir(user).filePath(package.id);
        QVERIFY(QFileInfo::exists(QDir(folder).filePath(QFileInfo(pluginFile).fileName())));
        QVERIFY(QFileInfo::exists(QDir(folder).filePath(package.companions.first())));
        QVERIFY(menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase")); // running
        QVERIFY(manager.isRemovable(package.id, user));
        QVERIFY(!manager.install(package, true, user, &error)); // already there
        QVERIFY(error.contains("remove it first"));

        // The page: the remove button only for the user's own plugin, after asking.
        auto settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(data.filePath("s.ini"), QSettings::IniFormat));
        PreferencesDialog dialog(settings.get());
        addDefaultPreferencesPages(dialog, &manager);
        auto *list = dialog.findChild<QTreeWidget *>(QStringLiteral("pluginList"));
        auto *remove = dialog.findChild<QPushButton *>(QStringLiteral("removePlugin"));
        QVERIFY(list && remove && dialog.findChild<QPushButton *>(QStringLiteral("installPlugin")));
        QTreeWidgetItem *mine = nullptr;
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = list->topLevelItem(i);
            if (item->data(0, Qt::UserRole).toString() == package.id)
                mine = item;
            else if (item->data(0, Qt::UserRole).toString() == other)
                list->setCurrentItem(item);
        }
        QVERIFY(mine);
        QVERIFY(!remove->isEnabled());
        list->setCurrentItem(mine);
        QVERIFY(remove->isEnabled());
        QVERIFY2(remove->text().contains(mine->text(0)), qPrintable(remove->text()));
        const auto answer = [](const QString &button) {
            QTimer::singleShot(0, [button] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                QVERIFY(box && box->objectName() == QLatin1String("removePluginQuestion"));
                for (QAbstractButton *b : box->buttons())
                    if (b->text() == button)
                        b->click();
            });
        };
        answer(QStringLiteral("Cancel"));
        remove->click();
        QVERIFY(manager.isRemovable(package.id, user)); // still there
        answer(QStringLiteral("Remove"));
        remove->click();
        QVERIFY(!manager.isRemovable(package.id, user));
        QVERIFY(!menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase"));
        const std::vector<PluginManager::Info> left = manager.plugins(); // a copy: one list for begin and end
        QVERIFY(std::none_of(left.begin(), left.end(), [&](const PluginManager::Info &info) { return info.id == package.id; }));
#ifndef Q_OS_WIN // Windows keeps the loaded library: deleted at the next start
        QVERIFY(!QFileInfo::exists(folder));
#endif
        for (int i = 0; i < list->topLevelItemCount(); ++i)
            QVERIFY(list->topLevelItem(i)->data(0, Qt::UserRole).toString() != package.id);
    }

    // What could not be deleted (Windows: a loaded library) goes at the next start and is never
    // loaded before.
    void removedPluginsAreDeletedAtTheNextStart()
    {
        QTemporaryDir data;
        const QString user = PluginManager::userDirectory(data.path());
        const QString leftover = QDir(user).filePath(QStringLiteral("org.example.old"));
        QVERIFY(QDir().mkpath(leftover));
        {
            QFile old(QDir(leftover).filePath(QStringLiteral("old.txt")));
            QVERIFY(old.open(QIODevice::WriteOnly));
        }
        QSettings storage(m_dir.filePath("leftovers.ini"), QSettings::IniFormat);
        storage.setValue("plugins/removeAtStart", QStringList{leftover});
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {user});
        QVERIFY(!QFileInfo::exists(leftover));
        QVERIFY(!storage.contains("plugins/removeAtStart"));
    }

    void externalPluginIsLoadedFromADirectory()
    {
        QSettings storage(m_dir.filePath("external.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QAction *anchor = menu.addSeparator();
        PluginManager manager(storage, &filters, &formats, &menu, anchor, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});

        const auto infos = manager.plugins();
        const auto sample = std::find_if(infos.begin(), infos.end(),
                                         [](const PluginManager::Info &info) { return info.id == "org.wplus.test.sample"; });
        QVERIFY2(sample != infos.end(), "sample plugin not found");
        QVERIFY2(sample->active, qPrintable(sample->error));
        QVERIFY(!sample->file.isEmpty());
        QVERIFY(menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase"));
        // A shortcut without a menu entry (1.21): kept with the plugin, removed with it.
        QAction *lower = menu.findChild<QAction *>("plugin:org.wplus.test.sample:lowerCase");
        QVERIFY(lower);
        QCOMPARE(lower->shortcut(), QKeySequence("Ctrl+Alt+Shift+L"));
        // Context menu entries (1.22): asked when the menu opens, gone with the plugin.
        QCOMPARE(manager.contextMenuProviders().size(), size_t(1));
        ContextMenuRequest request;
        std::vector<ContextMenuEntry> entries;
        manager.contextMenuProviders().front()->entries(request, entries);
        QVERIFY(entries.empty()); // nothing selected
        request.selectionEnd = 3;
        manager.contextMenuProviders().front()->entries(request, entries);
        QCOMPARE(entries.size(), size_t(1));
        QCOMPARE(entries[0].id, QStringLiteral("reverse"));
        QCOMPARE(entries[0].path, QStringList{"Sample"});
        QVERIFY(filters.hides(u"a secret"));
        QVERIFY(storage.value("plugins/org.wplus.test.sample/initialized").toBool());
        // The plugin found its helper library in its own folder.
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/answer").toInt(), 42);

        // Switched off at runtime: its menu entry, sub-menu and filter are gone ...
        manager.applyEnabled({"org.wplus.test.sample"});
        QVERIFY(!menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase"));
        QVERIFY(!menu.findChild<QAction *>("plugin:org.wplus.test.sample:lowerCase"));
        QVERIFY(manager.contextMenuProviders().empty());
        QVERIFY(!filters.hides(u"a secret"));
        for (QAction *entry : menu.actions())
            QVERIFY(!entry->menu() || entry->menu()->title() != "Sample");
        // ... and back on.
        manager.applyEnabled({});
        QVERIFY(menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase"));
        QVERIFY(filters.hides(u"a secret"));
    }

    // an external plugin brings its own translation; w+ installs it for the UI
    // language while the plugin is on, and takes the name from the metadata while it is off.
    void externalPluginTranslations()
    {
        setCurrentLanguage(QStringLiteral("de"));
        const auto english = qScopeGuard([] { setCurrentLanguage(QStringLiteral("en")); });
        QSettings storage(m_dir.filePath("translated.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QAction *anchor = menu.addSeparator();
        PluginManager manager(storage, &filters, &formats, &menu, anchor, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});
        const auto info = [&manager] {
            for (const PluginManager::Info &plugin : manager.plugins()) {
                if (plugin.id == QLatin1String("org.wplus.test.sample"))
                    return plugin;
            }
            return PluginManager::Info{};
        };
        QCOMPARE(info().name, QStringLiteral("Beispiel"));
        QCOMPARE(info().description, QStringLiteral("Ein Plugin für die Tests."));
        QAction *upper = menu.findChild<QAction *>("plugin:org.wplus.test.sample:upperCase");
        QVERIFY(upper);
        QCOMPARE(upper->text(), QStringLiteral("Großbuchstaben")); // its own catalog
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/uiLanguage").toString(), QStringLiteral("de"));
        // Off: its catalog is removed again; the list still shows the name from the metadata.
        manager.applyEnabled({"org.wplus.test.sample"});
        QCOMPARE(QCoreApplication::translate("SamplePlugin", "Upper Case"), QStringLiteral("Upper Case"));
        QCOMPARE(info().name, QStringLiteral("Beispiel"));
    }

    // English is the source language, yet a plugin may bring the plural forms of its %n texts.
    void externalPluginEnglishPlurals()
    {
        setCurrentLanguage(QStringLiteral("en"));
        QSettings storage(m_dir.filePath("english.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QAction *anchor = menu.addSeparator();
        PluginManager manager(storage, &filters, &formats, &menu, anchor, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});
        QCOMPARE(QCoreApplication::translate("SamplePlugin", "%n line(s)", nullptr, 1), QStringLiteral("1 line"));
        QCOMPARE(QCoreApplication::translate("SamplePlugin", "%n line(s)", nullptr, 2), QStringLiteral("2 lines"));
        QCOMPARE(QCoreApplication::translate("SamplePlugin", "Upper Case"), QStringLiteral("Upper Case"));
        manager.applyEnabled({"org.wplus.test.sample"});
        QCOMPARE(QCoreApplication::translate("SamplePlugin", "%n line(s)", nullptr, 2), QStringLiteral("2 line(s)"));
    }

    // Compatibility: plugins of the same major version and an older minor version
    // (down to kMinimumMinor) are loaded; others are listed with the reason.
    void apiVersions()
    {
        QCOMPARE(PluginManager::apiVersionOf("org.wplus.Plugin/1.21"), std::make_pair(1, 21));
        QCOMPARE(PluginManager::apiVersionOf("org.example.Other/1.0"), std::make_pair(-1, -1));
        QCOMPARE(PluginManager::apiVersionOf("org.wplus.Plugin/x"), std::make_pair(-1, -1));
        QVERIFY(PluginManager::isCompatible(WPLUS_PLUGIN_IID));
        QVERIFY(PluginManager::isCompatible(QStringLiteral("org.wplus.Plugin/1.%1").arg(PluginManager::kMinimumMinor)));
        QVERIFY(!PluginManager::isCompatible(QStringLiteral("org.wplus.Plugin/1.%1").arg(PluginManager::kMinimumMinor - 1)));
        QVERIFY(!PluginManager::isCompatible(QStringLiteral("org.wplus.Plugin/1.%1").arg(WPLUS_PLUGIN_API_MINOR + 1)));
        QVERIFY(!PluginManager::isCompatible("org.wplus.Plugin/2.0"));
    }

    // A plugin built against the frozen 1.21 header (tests/plugins/compat) still loads and works:
    // the shared structs have the sizes it was built with, the structs it returns arrive intact,
    // its commands and shortcut are there.
    void pluginBuiltForAnOlderVersionStillWorks()
    {
        QSettings storage(m_dir.filePath("compat.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QAction *anchor = menu.addSeparator();
        PluginManager manager(storage, &filters, &formats, &menu, anchor, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});
        const auto infos = manager.plugins();
        const auto compat = std::find_if(infos.begin(), infos.end(),
                                         [](const PluginManager::Info &info) { return info.id == "org.wplus.test.compat"; });
        QVERIFY2(compat != infos.end(), "compat plugin not found");
        QVERIFY2(compat->active, qPrintable(compat->error));
        QCOMPARE(compat->apiVersion, QStringLiteral("1.21"));

        const QString prefix = QStringLiteral("plugins/org.wplus.test.compat/sizes/");
#define WPLUS_CHECK_SIZE(type) QCOMPARE(storage.value(prefix + #type).toInt(), int(sizeof(wplus::type)))
        WPLUS_CHECK_SIZE(FilterRange);
        WPLUS_CHECK_SIZE(Token);
        WPLUS_CHECK_SIZE(StyledRange);
        WPLUS_CHECK_SIZE(BlockDecoration);
        WPLUS_CHECK_SIZE(InlineObject);
        WPLUS_CHECK_SIZE(LineFormat);
        WPLUS_CHECK_SIZE(FormatCommand);
        WPLUS_CHECK_SIZE(FormatRequest);
        WPLUS_CHECK_SIZE(FormatEdit);
        WPLUS_CHECK_SIZE(LinkSpan);
        WPLUS_CHECK_SIZE(LineBreak);
        WPLUS_CHECK_SIZE(TypingContext);
        WPLUS_CHECK_SIZE(TypingAction);
        WPLUS_CHECK_SIZE(CompletionItem);
        WPLUS_CHECK_SIZE(CompletionRequest);
        WPLUS_CHECK_SIZE(CompletionResult);
        WPLUS_CHECK_SIZE(InlineSuggestion);
        WPLUS_CHECK_SIZE(HoverRequest);
        WPLUS_CHECK_SIZE(DefinitionTarget);
        WPLUS_CHECK_SIZE(HoverInfo);
        WPLUS_CHECK_SIZE(InlayRequest);
        WPLUS_CHECK_SIZE(InlayHint);
        WPLUS_CHECK_SIZE(InlineRequest);
        WPLUS_CHECK_SIZE(StructureNode);
        WPLUS_CHECK_SIZE(SyntaxError);
        WPLUS_CHECK_SIZE(Symbol);
        WPLUS_CHECK_SIZE(StructureTree);
        WPLUS_CHECK_SIZE(BinaryRegion);
        WPLUS_CHECK_SIZE(BinaryStructure);
#undef WPLUS_CHECK_SIZE

        // A tree made in the plugin, read here.
        const FormatPlugin *format = formats.formatFor(QStringLiteral("a.compat"), {});
        QVERIFY(format);
        QCOMPARE(format->formatId(), QStringLiteral("compat"));
        const std::atomic_bool cancelled = false;
        const StructureTree tree = format->analyze("abc def", cancelled);
        QCOMPARE(tree.nodes.size(), size_t(1));
        QCOMPARE(tree.nodes[0].kind, StructureNode::Kind::Section);
        QCOMPARE(tree.nodes[0].nameLength, 3);
        QCOMPARE(tree.errors.size(), size_t(1));
        QCOMPARE(tree.errors[0].message, QStringLiteral("compat error"));
        QCOMPARE(tree.errors[0].severity, SyntaxError::Severity::Warning);
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(tree.symbols.size(), size_t(1));
        QCOMPARE(tree.symbols[0].name, QStringLiteral("compatSymbol"));
        QCOMPARE(tree.blocks.size(), size_t(1));
        QCOMPARE(tree.blocks[0].background, QColor(1, 2, 3));
        QCOMPARE(tree.blocks[0].padding, 7);
        std::unique_ptr<SyntaxHighlighter> highlighter(format->createHighlighter());
        std::vector<Token> tokens;
        highlighter->highlightLine("abc", tokens);
        QCOMPARE(tokens.size(), size_t(1));
        QCOMPARE(tokens[0].style, quint8(StyleBold));

        // Its command and its shortcut.
        QAction *command = menu.findChild<QAction *>("plugin:org.wplus.test.compat:command");
        QVERIFY(command);
        command->trigger();
        QVERIFY(storage.value("plugins/org.wplus.test.compat/triggered").toBool());
        QAction *shortcut = menu.findChild<QAction *>("plugin:org.wplus.test.compat:shortcut");
        QVERIFY(shortcut);
        QCOMPARE(shortcut->shortcut(), QKeySequence("Ctrl+Alt+Shift+C"));
    }

    void librariesThatAreNoPluginsAreIgnored()
    {
        QTemporaryDir directory;
        test::writeFile(directory, "zlib.dll", "not a plugin");
        test::writeFile(directory, "libz.so", "not a plugin");
        QSettings storage(m_dir.filePath("external3.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {directory.path()});
        for (const PluginManager::Info &info : manager.plugins())
            QVERIFY2(info.file.isEmpty(), qPrintable(info.file)); // only the built-in plugins
    }

    void pluginsCanBeSwitchedAtRuntime()
    {
        createWindow();
        open("a secret\n");
        setWords({"secret"}, FilterStyle::Censor);
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("a ******"));

        AppSettingsValues values = m_settings->values();
        values.disabledPlugins = {"org.wplus.converter", "org.wplus.badwordfilter"};
        m_settings->setValues(values);
        QVERIFY(!action("plugin:org.wplus.converter:asciiToHex"));
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("a secret"));
        const auto *pluginsMenu = m_window->findChild<QMenu *>("pluginsMenu");
        for (QAction *entry : pluginsMenu->actions())
            QVERIFY(!entry->menu() || entry->menu()->title() != "Converter"); // empty sub-menu removed

        values.disabledPlugins.clear();
        m_settings->setValues(values);
        QVERIFY(action("plugin:org.wplus.converter:asciiToHex"));
        QCOMPARE(view()->displayedLineText(0), QStringLiteral("a ******")); // settings were kept
    }

    void disabledExternalPluginIsListedButNotLoaded()
    {
        QSettings storage(m_dir.filePath("external2.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        manager.loadAll({"org.wplus.test.sample"}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});
        const auto infos = manager.plugins();
        const auto sample = std::find_if(infos.begin(), infos.end(),
                                         [](const PluginManager::Info &info) { return info.id == "org.wplus.test.sample"; });
        QVERIFY(sample != infos.end());
        QCOMPARE(sample->name, QStringLiteral("Sample")); // from the metadata, without loading
        QVERIFY(!sample->active);
        QVERIFY(!filters.hides(u"a secret"));
    }

    void bundledPluginsAreLibrariesOfTheirOwn()
    {
        // the plugins that come with w+ are in <program>/plugins, started in the order
        // of their metadata, and listed with translated names before they are loaded.
        QTranslator german;
        QVERIFY(german.load(QStringLiteral(":/i18n/wplus_de.qm")));
        QCoreApplication::installTranslator(&german);
        const auto removeTranslator = qScopeGuard([&] { QCoreApplication::removeTranslator(&german); });

        QSettings storage(m_dir.filePath("bundled.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        const QStringList ids{"org.wplus.badwordfilter", "org.wplus.converter", "org.wplus.textprediction", "org.wplus.checksums",
                              "org.wplus.json", "org.wplus.ini", "org.wplus.toml", "org.wplus.markdown", "org.wplus.yaml",
                              "org.wplus.xml", "org.wplus.http-headers", "org.wplus.csv", "org.wplus.log", "org.wplus.binaryformats", "org.wplus.archives",
                              "org.wplus.languages"};
        manager.loadAll(ids, {PluginManager::bundledDirectory()}); // all off: only the metadata is read
        std::vector<PluginManager::Info> listed = manager.plugins();
        QStringList found;
        for (const PluginManager::Info &info : listed) {
            found << info.id;
            QVERIFY2(info.bundled, qPrintable(info.file));
            QVERIFY2(info.error.isEmpty(), qPrintable(info.error));
            QVERIFY(!info.active);
        }
        QCOMPARE(found, ids);
        QCOMPARE(listed[4].name, QStringLiteral("JSON"));
        QCOMPARE(listed[14].name, QStringLiteral("Archivinhalt"));
        QCOMPARE(listed[15].name, QStringLiteral("Programmiersprachen"));

        manager.applyEnabled({});
        const std::vector<Plugin *> active = manager.activePlugins();
        QCOMPARE(active.size(), size_t(ids.size()));
        for (size_t i = 0; i < active.size(); ++i) {
            // The metadata (meta/<name>.json) says what the plugin says, also translated.
            QCOMPARE(active[i]->id(), ids[qsizetype(i)]);
            QCOMPARE(listed[i].name, active[i]->name());
            QCOMPARE(listed[i].description, active[i]->description());
        }
        FormatPlugin *json = formats.formatFor(QStringLiteral("a.json"), "{}");
        QVERIFY(json);
        QCOMPARE(json->formatId(), QStringLiteral("json"));
    }

    void pluginsUseTheWindowsServices()
    {
        // API 1.40: a toolbar button, the commands, find, count, the offline mode.
        QSettings storage(m_dir.filePath("services.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        QToolBar bar;
        QStatusBar statusBar;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        QStringList ran;
        QStringList found;
        QStringList counted;
        PluginManager::WindowServices services;
        services.toolBar = &bar;
        services.statusBar = &statusBar;
        services.commands = [] {
            return std::vector<HostCommand>{{QStringLiteral("save"), QStringLiteral("File › Save"), QStringLiteral("Ctrl+S")},
                                            {QStringLiteral("wordWrap"), QStringLiteral("View › Word Wrap"), QString()}};
        };
        services.runCommand = [&ran](const QString &id) {
            ran << id;
            return true;
        };
        services.findText = [&found](const QString &text, bool, bool wholeWord) { found << text + (wholeWord ? "/word" : ""); };
        services.countText = [&counted](const QString &text, bool, bool) { counted << text; };
        services.offline = [] { return true; };
        QStringList messages;
        services.statusMessage = [&messages](const QString &text, int) { messages << text; };
        QMap<QString, QString> secrets; // 1.42
        services.readSecret = [&secrets](const QString &key) -> std::optional<QString> {
            return secrets.contains(key) ? std::optional<QString>(secrets.value(key)) : std::nullopt;
        };
        services.writeSecret = [&secrets](const QString &key, const QString &value) {
            secrets.insert(key, value);
            return true;
        };
        manager.setWindowServices(services);
        manager.loadAll({}, {QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});

        QAction *button = bar.findChild<QAction *>("plugin:org.wplus.test.sample:button");
        QVERIFY(button);
        QVERIFY(bar.actions().contains(button));
        QVERIFY(statusBar.findChild<QWidget *>("sampleMeter")); // 1.41
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/commands").toInt(), 2);
        QVERIFY(storage.value("plugins/org.wplus.test.sample/offline").toBool());
        button->setChecked(true);
        QCOMPARE(ran, QStringList{"sample.ran"});
        QCOMPARE(found, QStringList{"needle/word"});
        QCOMPARE(counted, QStringList{"needle"});
        QCOMPARE(messages, QStringList{"sample says hello"});
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/secret").toString(), QStringLiteral("s3cret")); // 1.42
        QCOMPARE(secrets.keys(), QStringList{"plugins/org.wplus.test.sample/token"}); // its own name space
        // Switched off: the button goes, the separator before the plugins' buttons is hidden.
        manager.applyEnabled({"org.wplus.test.sample"});
        QVERIFY(!bar.findChild<QAction *>("plugin:org.wplus.test.sample:button"));
        QVERIFY(!statusBar.findChild<QWidget *>("sampleMeter"));
        for (QAction *action : bar.actions())
            QVERIFY(!action->isVisible());
    }

    void extensionsOfOtherPlugins()
    {
        // API 1.47: a plugin finds what the others hand out (the speech plugin the
        // voice commands of other plugins), never its own.
        QSettings storage(m_dir.filePath("extensions.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        manager.loadAll({}, {PluginManager::bundledDirectory(), QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)});
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/engines").toInt(), 1); // the languages plugin
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/ownVoice").toInt(), 0);
        VoiceCommandProvider *voice = nullptr;
        for (Plugin *plugin : manager.activePlugins())
            if (plugin->id() == QLatin1String("org.wplus.test.sample"))
                voice = static_cast<VoiceCommandProvider *>(plugin->extension(kVoiceCommandsExtension));
        QVERIFY(voice);
        const std::vector<VoiceCommandInfo> commands = voice->voiceCommands(QStringLiteral("de"));
        QCOMPARE(int(commands.size()), 1);
        QCOMPARE(commands[0].phrases, QStringList{"Rufe {text}"});
        QVERIFY(voice->runVoiceCommand(commands[0].id, {{QStringLiteral("text"), QStringLiteral("hallo")}}));
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/voice").toString(), QStringLiteral("shout:HALLO"));
    }

    void proposedChangesAreComparisons()
    {
        // API 1.43: a plugin's new version of the document, decided in a comparison.
        createWindow();
        m_window->newDocument();
        Document *document = m_window->currentEditor()->document();
        document->insert(0, "one\ntwo\nthree\n");
        // Only "two\n" is replaced: the rest of the copy is the document.
        ComparePage *page = m_window->proposeChange(QStringLiteral("Proposal"), QStringLiteral("TWO\nand a half\n"), 4, 8);
        QVERIFY(page);
        QCOMPARE(page->proposalSide(), 1);
        Document *proposal = page->document(false);
        QCOMPARE(proposal->read(0, proposal->size()), QByteArray("one\nTWO\nand a half\nthree\n"));
        QVERIFY(!proposal->isReadOnly()); // a working copy (1.44)
        QCOMPARE(document->read(0, document->size()), QByteArray("one\ntwo\nthree\n")); // nothing changes by itself
        QVERIFY(!m_window->proposeChange(QStringLiteral("again"), QStringLiteral("x"), -1, -1)); // not inside a comparison
        QTRY_VERIFY(page->result());
        auto *takeAll = page->findChild<QPushButton *>(QStringLiteral("takeAllButton"));
        QVERIFY(takeAll);
        QPointer<ComparePage> guard(page);
        takeAll->click();
        QCOMPARE(document->read(0, document->size()), QByteArray("one\nTWO\nand a half\nthree\n"));
        QTRY_VERIFY(!guard); // the comparison closes
        document->undo();
        QCOMPARE(document->read(0, document->size()), QByteArray("one\ntwo\nthree\n"));

        // Discarded: the document stays; all of it replaced when no range is given.
        page = m_window->proposeChange(QStringLiteral("Proposal"), QStringLiteral("other\n"), -1, -1);
        QVERIFY(page);
        QCOMPARE(page->document(false)->read(0, 6), QByteArray("other\n"));
        guard = page;
        page->findChild<QPushButton *>(QStringLiteral("discardButton"))->click();
        QTRY_VERIFY(!guard);
        QCOMPARE(document->read(0, document->size()), QByteArray("one\ntwo\nthree\n"));
    }

    void documentsForPlugins()
    {
        // API 1.44: the open documents, their texts, proposals for any of them.
        createWindow();
        m_window->newDocument();
        Document *unsaved = m_window->currentEditor()->document();
        unsaved->insert(0, QString::fromUtf8("äh\n").toUtf8());
        const QString path = m_dir.filePath(QStringLiteral("other.txt"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("alpha\nbeta\n");
        }
        std::vector<OpenDocument> list = m_window->openDocumentList();
        QCOMPARE(int(list.size()), 1);
        QVERIFY(list[0].active);
        QVERIFY(list[0].filePath.isEmpty());
        QCOMPARE(m_window->openDocumentText(list[0].name).value_or(QString()), QString::fromUtf8("äh\n"));
        QVERIFY(!m_window->openDocumentText(path)); // not open

        // A file that is not open is opened for its proposal.
        ComparePage *page = m_window->proposeDocumentChange(path, QStringLiteral("Proposal"), QStringLiteral("alpha\nBETA\n"), -1, -1);
        QVERIFY(page);
        QCOMPARE(m_window->openDocumentText(path).value_or(QString()), QStringLiteral("alpha\nbeta\n"));
        QCOMPARE(m_window->proposalText(QStringLiteral("other.txt")).value_or(QString()), QStringLiteral("alpha\nBETA\n"));
        list = m_window->openDocumentList();
        QCOMPARE(int(list.size()), 2);
        QVERIFY(std::any_of(list.begin(), list.end(), [](const OpenDocument &d) { return d.proposal && d.name == "other.txt"; }));

        // The user edits the working copy; a second proposal replaces it in the same comparison.
        Document *copy = page->document(false);
        copy->insert(copy->size(), "gamma\n");
        QCOMPARE(m_window->proposalText(path).value_or(QString()), QStringLiteral("alpha\nBETA\ngamma\n"));
        const int tabs = m_window->findChild<QTabWidget *>()->count();
        QCOMPARE(m_window->proposeDocumentChange(path, QStringLiteral("Proposal"), QStringLiteral("ALPHA\nBETA\ngamma\n"), -1, -1), page);
        QCOMPARE(m_window->findChild<QTabWidget *>()->count(), tabs);
        QCOMPARE(m_window->proposalText(path).value_or(QString()), QStringLiteral("ALPHA\nBETA\ngamma\n"));

        QPointer<ComparePage> guard(page);
        page->findChild<QPushButton *>(QStringLiteral("discardButton"))->click();
        QTRY_VERIFY(!guard);
        QVERIFY(!m_window->proposalText(path));
        QVERIFY(!m_window->proposeDocumentChange(m_dir.filePath(QStringLiteral("nowhere/new.txt")), QStringLiteral("x"), QStringLiteral("y"), -1, -1));

        // A new file: an empty tab for its path, nothing on disk; closed again when discarded.
        const QString fresh = m_dir.filePath(QStringLiteral("fresh.json"));
        auto *tabWidget = m_window->findChild<QTabWidget *>();
        const int before = tabWidget->count();
        page = m_window->proposeDocumentChange(fresh, QStringLiteral("Proposal"), QStringLiteral("{\n  \"a\": 1\n}\n"), -1, -1);
        QVERIFY(page);
        QVERIFY(!QFileInfo::exists(fresh));
        QCOMPARE(tabWidget->count(), before + 2); // the document and its comparison
        QCOMPARE(m_window->openDocumentText(fresh).value_or(QStringLiteral("?")), QString());
        guard = page;
        page->findChild<QPushButton *>(QStringLiteral("discardButton"))->click();
        QTRY_VERIFY(!guard);
        QTRY_COMPARE(tabWidget->count(), before);
        QVERIFY(!m_window->openDocumentText(fresh));
        QVERIFY(!QFileInfo::exists(fresh));

        // Taken over: an unsaved document for the path; saving creates the file.
        page = m_window->proposeDocumentChange(fresh, QStringLiteral("Proposal"), QStringLiteral("{\n  \"a\": 1\n}\n"), -1, -1);
        QVERIFY(page);
        guard = page;
        QSignalSpy compared(page, &ComparePage::compared); // Take All needs the differences
        QTRY_VERIFY(compared.count() > 0);
        page->findChild<QPushButton *>(QStringLiteral("takeAllButton"))->click();
        QTRY_VERIFY(!guard);
        QCOMPARE(tabWidget->count(), before + 1);
        QVERIFY(m_window->currentEditor()->document()->isModified());
        QCOMPARE(m_window->currentEditor()->document()->filePath(), QFileInfo(fresh).absoluteFilePath());
        QVERIFY(!QFileInfo::exists(fresh));
        m_window->findChild<QAction *>(QStringLiteral("save"))->trigger();
        QFile saved(fresh);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(saved.readAll().replace("\r\n", "\n") == "{\n  \"a\": 1\n}\n");
    }

    void structureForPlugins()
    {
        // API 1.45: the outline and JSONPath/XPath of an open document, answered later.
        createWindow();
        const QString path = m_dir.filePath(QStringLiteral("users.json"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("{\n  \"users\": [\n    {\"name\": \"Ann\", \"age\": 30},\n    {\"name\": \"Bob\", \"age\": 40}\n  ]\n}\n");
        }
        m_window->openFiles({path});
        const auto ask = [this](const QString &document, const QString &query, int max) {
            std::optional<StructureAnswer> answer;
            m_window->documentStructure(document, query, max, [&answer](const StructureAnswer &a) { answer = a; });
            if (!QTest::qWaitFor([&answer] { return answer.has_value(); }, 10000))
                return StructureAnswer{false, QStringLiteral("no answer")};
            return *answer;
        };
        StructureAnswer answer = ask(path, QStringLiteral("$.users[*].name"), 10);
        QVERIFY2(answer.ok, qPrintable(answer.error));
        QCOMPARE(answer.formatId, QStringLiteral("json"));
        QCOMPARE(int(answer.entries.size()), 2);
        QCOMPARE(answer.entries[0].detail, QStringLiteral("\"Ann\""));
        QCOMPARE(answer.entries[1].line, 3);
        QVERIFY2(answer.entries[1].label.contains(QStringLiteral("users[1]")), qPrintable(answer.entries[1].label));
        answer = ask(QStringLiteral("users.json"), QStringLiteral("$..age"), 1);
        QVERIFY(answer.ok);
        QCOMPARE(int(answer.entries.size()), 1);
        QVERIFY(answer.truncated);

        answer = ask(path, {}, 100); // the outline
        QVERIFY(answer.ok);
        QStringList outline;
        for (const StructureEntry &entry : answer.entries)
            outline << QStringLiteral("%1%2 %3").arg(QString(entry.depth * 2, QLatin1Char(' ')), entry.label, entry.detail);
        QVERIFY2(outline.contains(QStringLiteral("  users [2]")), qPrintable(outline.join('|')));
        QVERIFY2(outline.contains(QStringLiteral("      name ")), qPrintable(outline.join('|')));

        QVERIFY(!ask(path, QStringLiteral("$.users[["), 10).ok);         // not a path
        QVERIFY(!ask(m_dir.filePath("missing.json"), {}, 10).ok);       // not open
        m_window->newDocument();
        const StructureAnswer plain = ask({}, {}, 10);                   // plain text in front
        QVERIFY(!plain.ok);
        QVERIFY(plain.error.contains(QStringLiteral("no structure")));
    }

    void windowCommandsForPlugins()
    {
        // The window's own services: commands from the menus, run by id.
        createWindow();
        m_window->newDocument();
        QAction *spaces = action("toggleWhitespace");
        QVERIFY(spaces);
        const bool before = spaces->isChecked();
        QVERIFY(m_window->runCommand(QStringLiteral("toggleWhitespace")));
        QCOMPARE(spaces->isChecked(), !before);
        QVERIFY(!m_window->runCommand(QStringLiteral("noSuchCommand")));
        bool listed = false;
        for (const HostCommand &command : m_window->hostCommands())
            listed |= command.id == QLatin1String("toggleWhitespace") && command.checkable && !command.path.isEmpty();
        QVERIFY(listed);
        // The Language menu is filled when it opens; its formats are listed and run anyway.
        bool json = false;
        for (const HostCommand &command : m_window->hostCommands())
            json |= command.id == QLatin1String("format:json") && command.path.endsWith(QStringLiteral(" › JSON"));
        QVERIFY(json);
        QVERIFY(m_window->runCommand(QStringLiteral("format:json")));
        QCOMPARE(m_window->currentEditor()->format()->formatId(), QStringLiteral("json"));
        QVERIFY(m_window->runCommand(QStringLiteral("format:auto")));
    }

    void emptyFirstDocumentNeedsNoPlugins()
    {
        // main() shows the window at once for an empty new document; plugins start afterwards
        //. A file or text waits (at most 250 ms) so its first frame is colored.
        createWindow();
        m_window->newDocument();
        QVERIFY(!m_window->firstFrameNeedsPlugins());
        open("int main() {}\n");
        QVERIFY(m_window->firstFrameNeedsPlugins());
    }

    void bundledPluginsCanLoadInTheBackground()
    {
        // main() loads them on worker threads; they start in their order once loaded.
        QSettings storage(m_dir.filePath("background.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        QSignalSpy finished(&manager, &PluginManager::loadingFinished);
        manager.loadAll({"org.wplus.converter"}, {PluginManager::bundledDirectory()},
                        PluginManager::Loading::InBackground);
        QVERIFY(manager.isLoading());
        QVERIFY(finished.wait(60000));
        QVERIFY(!manager.isLoading());
        QCOMPARE(finished.count(), 1);
        QStringList started;
        for (Plugin *plugin : manager.activePlugins())
            started << plugin->id();
        QCOMPARE(started.size(), 15); // all but the switched off converter
        QVERIFY(!started.contains("org.wplus.converter"));
        QCOMPARE(started.first(), QStringLiteral("org.wplus.badwordfilter"));
        QCOMPARE(started.last(), QStringLiteral("org.wplus.languages"));
        QVERIFY(formats.formatFor(QStringLiteral("a.yaml"), "a: 1"));
        // Switching it on afterwards loads it as usual.
        manager.applyEnabled({});
        QCOMPARE(manager.activePlugins().size(), size_t(16));
    }

    void externalPluginsLoadInTheBackgroundWithTheirOwnLibraries()
    {
        // external plugins too, after the bundled ones; the sample plugin calls into
        // the helper library next to it, which is found without SetDllDirectory.
        QSettings storage(m_dir.filePath("background-external.ini"), QSettings::IniFormat);
        DisplayFilterSet filters;
        FormatRegistry formats;
        QMenu menu;
        PluginManager manager(storage, &filters, &formats, &menu, nullptr, [] { return nullptr; }, nullptr);
        QSignalSpy finished(&manager, &PluginManager::loadingFinished);
        manager.loadAll({}, {PluginManager::bundledDirectory(), QStringLiteral(WPLUS_SAMPLE_PLUGIN_DIR)},
                        PluginManager::Loading::InBackground);
        QVERIFY(manager.isLoading());
        QVERIFY(finished.wait(60000));
        QStringList started;
        for (Plugin *plugin : manager.activePlugins())
            started << plugin->id();
        QCOMPARE(started.size(), 18); // 16 bundled, the compat and the sample plugin
        QCOMPARE(started.last(), QStringLiteral("org.wplus.test.sample")); // after the bundled ones
        QCOMPARE(storage.value("plugins/org.wplus.test.sample/answer").toInt(), 42);
    }
};

QTEST_MAIN(TestPlugins)
#include "tst_plugins.moc"
