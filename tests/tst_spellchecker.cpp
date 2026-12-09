// Spell checking in the editor: the worker that checks words, the red marks of a view,
// and the window's context menu (suggestions, add to dictionary). Uses the German dictionary in
// assets-test/dictionaries (skipped while it is missing).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/PreferencesDialog.h"
#include "app/SpellDictionaries.h"
#include "app/SpellDownloads.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "spelling/SpellChecker.h"
#include "app/IssuesPanel.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QLabel>
#include <QSignalSpy>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QMenu>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

const QString kAssets = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/dictionaries/");

bool haveGerman()
{
    return QFile::exists(kAssets + QStringLiteral("de/index.dic"));
}

SpellChecker::Language german()
{
    return {QStringLiteral("de"), kAssets + QStringLiteral("de/index.aff"), kAssets + QStringLiteral("de/index.dic")};
}

// Copies a downloaded dictionary into a data directory, as SpellDownloads will.
void install(const QString &dataDirectory, const QString &id)
{
    const QString target = SpellDictionaries::folder(dataDirectory) + QLatin1Char('/') + id;
    QDir().mkpath(target);
    for (const char *file : {"index.aff", "index.dic"})
        QFile::copy(kAssets + id + QLatin1Char('/') + QLatin1String(file), target + QLatin1Char('/') + QLatin1String(file));
}

QAction *findAction(const QMenu *menu, const QString &name, const QString &text = {})
{
    for (QAction *action : menu->actions()) {
        if (action->menu()) {
            if (QAction *found = findAction(action->menu(), name, text))
                return found;
        } else if (action->objectName() == name && (text.isEmpty() || action->text() == text)) {
            return action;
        }
    }
    return nullptr;
}

} // namespace

class TestSpellChecker : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        if (!haveGerman())
            QSKIP("dictionary not downloaded (assets-test/dictionaries/README.md)");
    }

    void wordsAreCheckedOnAWorker()
    {
        SpellChecker checker;
        checker.setLanguages({german()});
        QCOMPARE(checker.state(QStringLiteral("Haus")), SpellChecker::State::Unknown); // queued
        QTRY_COMPARE_WITH_TIMEOUT(checker.state(QStringLiteral("Haus")), SpellChecker::State::Right, 30000);
        QCOMPARE(checker.state(QStringLiteral("Fehlerrtext")), SpellChecker::State::Unknown);
        QTRY_COMPARE_WITH_TIMEOUT(checker.state(QStringLiteral("Fehlerrtext")), SpellChecker::State::Wrong, 30000);
        // Hyphenated words: right when every part is ("E-Mail-Adresse").
        checker.state(QStringLiteral("Haus-Tür"));
        QTRY_COMPARE_WITH_TIMEOUT(checker.state(QStringLiteral("Haus-Tür")), SpellChecker::State::Right, 30000);
        // The user's words and ignored words are right at once.
        checker.addUserWord(QStringLiteral("Fehlerrtext"));
        QCOMPARE(checker.state(QStringLiteral("Fehlerrtext")), SpellChecker::State::Right);
        checker.ignore(QStringLiteral("Xyzzy"));
        QCOMPARE(checker.state(QStringLiteral("Xyzzy")), SpellChecker::State::Right);
        QVERIFY(checker.suggest(QStringLiteral("Hauss")).contains(QStringLiteral("Haus")));
        // Off: nothing is wrong.
        checker.setEnabled(false);
        QCOMPARE(checker.state(QStringLiteral("Qwrtz")), SpellChecker::State::Right);
    }

    void viewsMarkMisspelledWords()
    {
        SpellChecker checker;
        checker.setLanguages({german()});
        Document document;
        const QByteArray text = "Das ist ein Hauss mit Garten.\n";
        document.insert(0, text);
        EditorView view(&document);
        view.setSpellService(&checker);
        const qint64 wrong = text.indexOf("Hauss") + 2;
        QTRY_VERIFY_WITH_TIMEOUT(view.misspellingAt(wrong).has_value(), 30000);
        QCOMPARE(view.misspellingAt(wrong)->word, QStringLiteral("Hauss"));
        QCOMPARE(view.misspellingAt(wrong)->start, qint64(text.indexOf("Hauss")));
        QTRY_VERIFY(checker.isIdle());
        QVERIFY(!view.misspellingAt(text.indexOf("Garten")));
        QVERIFY(view.replaceRange(view.misspellingAt(wrong)->start, view.misspellingAt(wrong)->end, QStringLiteral("Haus")));
        QCOMPARE(document.read(0, document.size()), QByteArray("Das ist ein Haus mit Garten.\n"));
    }

    void contextMenuOffersSuggestions()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000); // wplus_spelling is loaded after the start
        QCOMPARE(window.spellChecker()->languages(), QStringList{"de"});
        window.openFiles({test::writeFile(dir, "notes.txt", "Das ist ein Hauss.\n")});
        EditorView *view = window.currentEditor();
        const qint64 at = 13;
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(at).has_value(), 30000);

        QMenu menu;
        view->fillContextMenu(&menu, at);
        QAction *suggestion = findAction(&menu, QStringLiteral("spellingSuggestion"), QStringLiteral("Haus"));
        QVERIFY(suggestion);
        QVERIFY(findAction(&menu, QStringLiteral("spellingAdd")));
        QVERIFY(findAction(&menu, QStringLiteral("cut"))); // the rest of the menu is still there
        suggestion->trigger();
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("Das ist ein Haus.\n"));

        // Add to the dictionary: kept in <data>/dictionaries/user.txt.
        view->setSelection(0, 0);
        view->replaceRange(12, 16, QStringLiteral("Wplushaus"));
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(14).has_value(), 30000);
        QMenu second;
        view->fillContextMenu(&second, 14);
        findAction(&second, QStringLiteral("spellingAdd"))->trigger();
        QVERIFY(!view->misspellingAt(14));
        QCOMPARE(SpellDictionaries::userWords(dir.path()), QStringList{"Wplushaus"});
    }

    // the list of the whole document's mistakes (also lines far from the visible ones),
    // and Shift+F7 on a selection the format normally skips.
    void issuesPanelAndSelectionShortcut()
    {
        if (!haveGerman())
            QSKIP("dictionary not downloaded (assets-test/dictionaries/README.md)");
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);
        QByteArray text = "Das ist ein Hauss.\n";
        for (int i = 0; i < 300; ++i)
            text += "Das ist gut.\n";
        text += "Ein Fehlerrtext am Ende.\n";
        window.openFiles({test::writeFile(dir, "notes.txt", text)});
        EditorView *view = window.currentEditor();
        QVERIFY(!window.findChild<IssuesPanel *>()); // off by default, not made
        QAction *show = window.findChild<QAction *>(QStringLiteral("spellingIssues"));
        QVERIFY(show && !show->isChecked());
        show->trigger();
        auto *panel = window.findChild<IssuesPanel *>(QStringLiteral("spellingIssuesPanel"));
        QVERIFY(panel);
        QTRY_COMPARE_WITH_TIMEOUT(panel->tree()->topLevelItemCount(), 2, 30000);
        QCOMPARE(panel->tree()->topLevelItem(0)->text(1), QStringLiteral("Hauss"));
        QCOMPARE(panel->tree()->topLevelItem(1)->text(0), QStringLiteral("302")); // the last line
        QCOMPARE(panel->tree()->topLevelItem(1)->text(1), QStringLiteral("Fehlerrtext"));
        emit panel->tree()->itemClicked(panel->tree()->topLevelItem(1), 0);
        QCOMPARE(view->selectionStart(), qint64(text.indexOf("Fehlerrtext")));
        QCOMPARE(view->selectionEnd(), qint64(text.indexOf("Fehlerrtext") + 11));

        // Shift+F7: the selection is checked as text, also where the format skips words.
        QAction *check = window.findChild<QAction *>(QStringLiteral("checkSelectionSpelling"));
        QVERIFY(check);
        QCOMPARE(check->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F7));
        const QByteArray code = "var Fehlerwortt = 1;\n";
        window.openFiles({test::writeFile(dir, "Program.cs", code)});
        EditorView *cs = window.currentEditor();
        QTRY_VERIFY(cs->format());
        const qint64 word = code.indexOf("Fehlerwortt");
        QTest::qWait(500);
        QVERIFY(!cs->misspellingAt(word + 2)); // code: not checked
        cs->setSelection(word, word + 11);
        check->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(cs->misspellingAt(word + 2).has_value(), 30000);
    }

    // The user's example: text in a C# string is checked, the code around it is not.
    void stringsInCode()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000); // wplus_spelling is loaded after the start
        const QByteArray text = "MessageBox.Show(\"Das ist ein Fehlerrtext\", \"Title\");\nvar x = \"Enum::Entry1\";\n";
        window.openFiles({test::writeFile(dir, "Program.cs", text)});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->format());
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(text.indexOf("Fehlerrtext")).has_value(), 30000);
        QTRY_VERIFY(window.spellChecker()->isIdle());
        QVERIFY(!view->misspellingAt(text.indexOf("MessageBox") + 2));
        QVERIFY(!view->misspellingAt(text.indexOf("Entry1")));
    }

    // Downloads go into <data>/dictionaries/<id>, all or nothing (file:// instead of the web in tests).
    void downloads()
    {
        QTemporaryDir dir;
        SpellDownloads downloads(dir.path());
        downloads.setSource(QUrl::fromLocalFile(kAssets).toString() + QStringLiteral("%1/"));
        QSignalSpy finished(&downloads, &SpellDownloads::finished);
        downloads.download(QStringLiteral("de"));
        QVERIFY(downloads.isDownloading(QStringLiteral("de")));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
        QCOMPARE(finished[0][1].toBool(), true);
        QCOMPARE(SpellDictionaries::installed(dir.path()), QStringList{"de"});
        QVERIFY(QFile::exists(SpellDictionaries::folder(dir.path()) + QStringLiteral("/de/license")));
        // A language the source does not have: nothing is left behind.
        downloads.download(QStringLiteral("zz"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 30000);
        QCOMPARE(finished[1][1].toBool(), false);
        QCOMPARE(QDir(SpellDictionaries::folder(dir.path())).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList{"de"});
        QVERIFY(downloads.remove(QStringLiteral("de")));
        QVERIFY(SpellDictionaries::installed(dir.path()).isEmpty());
        QVERIFY(!downloads.remove(QStringLiteral("../x"))); // never outside the folder
    }

    // Preferences > Spelling: download a language, tick it, own words.
    void preferencesPage()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        PreferencesDialog dialog(&settings);
        addDefaultPreferencesPages(dialog);
        dialog.showPage({PreferencesDialog::tr("Spelling")});
        auto *languages = dialog.findChild<QTreeWidget *>(QStringLiteral("spellLanguages"));
        auto *source = dialog.findChild<QLineEdit *>(QStringLiteral("spellSource"));
        auto *download = dialog.findChild<QPushButton *>(QStringLiteral("spellDownload"));
        auto *words = dialog.findChild<QPlainTextEdit *>(QStringLiteral("spellUserWords"));
        QVERIFY(languages && source && download && words);
        source->setText(QUrl::fromLocalFile(kAssets).toString() + QStringLiteral("%1/"));
        const auto itemOf = [languages](const QString &id) -> QTreeWidgetItem * {
            for (int i = 0; i < languages->topLevelItemCount(); ++i) {
                if (languages->topLevelItem(i)->data(0, Qt::UserRole).toString() == id)
                    return languages->topLevelItem(i);
            }
            return nullptr;
        };
        QVERIFY(itemOf(QStringLiteral("en-GB")));
        QVERIFY(!(itemOf(QStringLiteral("en-GB"))->flags() & Qt::ItemIsUserCheckable)); // not installed yet
        languages->setCurrentItem(itemOf(QStringLiteral("en-GB")));
        download->click();
        QTRY_VERIFY_WITH_TIMEOUT(itemOf(QStringLiteral("en-GB")) && itemOf(QStringLiteral("en-GB"))->checkState(0) == Qt::Checked, 30000);
        words->setPlainText(QStringLiteral("Wplus\nQtCreator\n"));
        dialog.apply();
        QCOMPARE(settings.values().spellLanguages, QStringList{"en-GB"});
        QCOMPARE(SpellDictionaries::userWords(dir.path()), (QStringList{"QtCreator", "Wplus"}));
        QVERIFY(settings.values().spellDownloadSource.startsWith(QStringLiteral("file:")));
    }

    // The dictionaries that come with w+: German and English, each with its license,
    // and they work.
    void shippedDictionaries()
    {
        const QString shipped = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/../resources/dictionaries");
        qputenv("WPLUS_DICTIONARY_DIR", shipped.toUtf8());
        const auto reset = qScopeGuard([] { qputenv("WPLUS_DICTIONARY_DIR", "none"); });
        QTemporaryDir dir;
        QCOMPARE(SpellDictionaries::installed(dir.path()), (QStringList{"de", "en"}));
        QVERIFY(QFile::exists(shipped + QStringLiteral("/de/license")));
        QVERIFY(QFile::exists(shipped + QStringLiteral("/de/GPL-2.txt")));
        QVERIFY(QFile::exists(shipped + QStringLiteral("/de/GPL-3.txt")));
        QVERIFY(QFile::exists(shipped + QStringLiteral("/en/license")));
        QVERIFY(QFile::exists(shipped + QStringLiteral("/README.md")));
        SpellChecker checker;
        const std::vector<SpellLanguage> languages =
            SpellDictionaries::languagesFor(dir.path(), {QStringLiteral("de"), QStringLiteral("en")});
        QCOMPARE(languages.size(), size_t(2));
        QVERIFY(languages[0].aff.startsWith(shipped));
        checker.setLanguages(languages);
        for (const char *word : {"Haus", "house"}) {
            checker.state(QString::fromLatin1(word));
            QTRY_COMPARE_WITH_TIMEOUT(checker.state(QString::fromLatin1(word)), SpellChecker::State::Right, 30000);
        }
        checker.state(QStringLiteral("Fehlerrtext"));
        QTRY_COMPARE_WITH_TIMEOUT(checker.state(QStringLiteral("Fehlerrtext")), SpellChecker::State::Wrong, 30000);
    }

    // Two folders like the plugins: the user's and the program's. The user's copy wins; only it
    // can be removed.
    void dictionariesInTwoFolders()
    {
        QTemporaryDir program;
        QTemporaryDir dir;
        install(program.path() + QStringLiteral("/.."), QStringLiteral("de")); // fills <parent>/dictionaries
        const QString bundled = QDir::cleanPath(program.path() + QStringLiteral("/../dictionaries"));
        qputenv("WPLUS_DICTIONARY_DIR", bundled.toUtf8());
        const auto reset = qScopeGuard([bundled] {
            qputenv("WPLUS_DICTIONARY_DIR", "none");
            QDir(bundled).removeRecursively();
        });
        QCOMPARE(SpellDictionaries::bundledFolder(), bundled);
        QCOMPARE(SpellDictionaries::installed(dir.path()), QStringList{"de"});
        QCOMPARE(SpellDictionaries::folderOf(dir.path(), QStringLiteral("de")), bundled);
        QVERIFY(!SpellDictionaries::isUsers(dir.path(), QStringLiteral("de")));
        install(dir.path(), QStringLiteral("en"));
        install(dir.path(), QStringLiteral("de"));
        QCOMPARE(SpellDictionaries::installed(dir.path()), (QStringList{"de", "en"}));
        QCOMPARE(SpellDictionaries::folderOf(dir.path(), QStringLiteral("de")), SpellDictionaries::folder(dir.path()));
        QVERIFY(SpellDictionaries::isUsers(dir.path(), QStringLiteral("de")));
        const auto languages = SpellDictionaries::languagesFor(dir.path(), {QStringLiteral("de")});
        QCOMPARE(languages.size(), size_t(1));
        QVERIFY(languages[0].dic.startsWith(SpellDictionaries::folder(dir.path())));
        QDir(SpellDictionaries::folder(dir.path()) + QStringLiteral("/de")).removeRecursively();
        QCOMPARE(SpellDictionaries::folderOf(dir.path(), QStringLiteral("de")), bundled); // the program's again
    }

    // Offline mode: nothing to download, the folders are named instead; the shipped
    // dictionaries cannot be removed; "Search on the Internet" is gone. Preferences > Network
    // switches the spelling page while the dialog is open.
    void offlineMode()
    {
        QTemporaryDir program;
        const QString bundled = program.filePath(QStringLiteral("dictionaries"));
        QDir().mkpath(bundled + QStringLiteral("/de"));
        for (const char *file : {"index.aff", "index.dic"})
            QFile::copy(kAssets + QStringLiteral("de/") + QLatin1String(file), bundled + QStringLiteral("/de/") + QLatin1String(file));
        qputenv("WPLUS_DICTIONARY_DIR", bundled.toUtf8());
        const auto reset = qScopeGuard([] { qputenv("WPLUS_DICTIONARY_DIR", "none"); });
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.offline = true;
        settings.setValues(values);

        PreferencesDialog dialog(&settings);
        addDefaultPreferencesPages(dialog);
        dialog.show();
        dialog.showPage({PreferencesDialog::tr("Spelling")});
        auto *languages = dialog.findChild<QTreeWidget *>(QStringLiteral("spellLanguages"));
        auto *download = dialog.findChild<QPushButton *>(QStringLiteral("spellDownload"));
        auto *remove = dialog.findChild<QPushButton *>(QStringLiteral("spellRemove"));
        auto *offlineNote = dialog.findChild<QLabel *>(QStringLiteral("spellOfflineNote"));
        auto *source = dialog.findChild<QLineEdit *>(QStringLiteral("spellSource"));
        QVERIFY(languages && download && remove && offlineNote && source);
        QVERIFY(download->isHidden());
        QVERIFY(!source->isVisibleTo(&dialog));
        QVERIFY(!offlineNote->isHidden());
        QVERIFY(offlineNote->text().contains(QDir::toNativeSeparators(bundled)));
        QCOMPARE(languages->topLevelItemCount(), 1); // only what is there, nothing to download
        languages->setCurrentItem(languages->topLevelItem(0));
        QCOMPARE(languages->topLevelItem(0)->data(0, Qt::UserRole).toString(), QStringLiteral("de"));
        QVERIFY(languages->topLevelItem(0)->flags() & Qt::ItemIsUserCheckable);
        QVERIFY(!remove->isEnabled()); // comes with w+
        // Online again in Preferences > Network: the downloads are back at once.
        dialog.findChild<QRadioButton *>(QStringLiteral("networkOnline"))->setChecked(true);
        QVERIFY(!download->isHidden());
        QVERIFY(offlineNote->isHidden());
        QVERIFY(languages->topLevelItemCount() > 1);

        MainWindow window(&settings);
        QAction *search = window.findChild<QAction *>(QStringLiteral("searchInternet"));
        QVERIFY(search && !search->isVisible());
        values = settings.values();
        values.offline = false;
        settings.setValues(values);
        QVERIFY(search->isVisible());
    }

    // wplus_spelling is loaded on a worker after the window is made; the views get it then.
    void spellingIsLoadedAfterTheStart()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "early.txt", "Ein Hauss.\n")});
        QVERIFY(!window.spellChecker()); // the window does not wait for it
        QVERIFY(!window.currentEditor()->misspellingAt(6));
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(window.currentEditor()->misspellingAt(6).has_value(), 30000);
    }

    // NSIS (user, 2026-11-15): its keywords and the programs its strings call are no mistakes;
    // other words in the same string are still checked.
    void wordsOfTheFormat()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);
        const QByteArray text = "DetailPrint \"Exec und cmd mit Fehlerrtext\"\n"
                                "nsExec::Exec 'cmd /C $ROOTDIR\\php\\php.exe -f $ROOTDIR\\aidtemp\\update.php'\n";
        window.openFiles({test::writeFile(dir, "setup.nsi", text)});
        EditorView *view = window.currentEditor();
        QTRY_COMPARE(view->format() ? view->format()->formatId() : QString(), QStringLiteral("nsis"));
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(text.indexOf("Fehlerrtext")).has_value(), 30000);
        QTRY_VERIFY(window.spellChecker()->isIdle());
        QVERIFY(!view->misspellingAt(text.indexOf("Exec und") + 1)); // a keyword of NSIS
        QVERIFY(!view->misspellingAt(text.indexOf("cmd mit") + 1));   // "spellIgnore"
        QVERIFY(!view->misspellingAt(text.indexOf("aidtemp") + 2));   // a path
    }

    // Check Spelling In: a selection as text in a chosen language; the format's own words count
    // then, suggestions come from that language, the range follows edits (user, 2026-11-15).
    void checkTheSelectionInALanguage()
    {
        if (!QFile::exists(kAssets + QStringLiteral("en/index.dic")))
            QSKIP("English dictionary not downloaded");
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        install(dir.path(), QStringLiteral("en"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);

        // NSIS: "Exec" and "cmd" are skipped normally, checked in a checked selection.
        const QByteArray nsis = "DetailPrint \"Exec und cmd mit Text\"\n";
        window.openFiles({test::writeFile(dir, "setup.nsi", nsis)});
        EditorView *view = window.currentEditor();
        QTRY_COMPARE(view->format() ? view->format()->formatId() : QString(), QStringLiteral("nsis"));
        QTRY_VERIFY(window.spellChecker()->isIdle());
        QVERIFY(!view->misspellingAt(nsis.indexOf("Exec") + 1));
        view->setSelection(nsis.indexOf("Exec"), nsis.indexOf("Text\"") + 4);
        QMenu menu;
        view->fillContextMenu(&menu, view->caretPosition());
        QAction *german = findAction(&menu, QStringLiteral("spellCheckIn:de"));
        QVERIFY(german);
        german->trigger();
        view->setSelection(0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(nsis.indexOf("Exec") + 1).has_value(), 30000);
        QCOMPARE(view->misspellingAt(nsis.indexOf("Exec") + 1)->language, QStringLiteral("de"));
        QVERIFY(!view->misspellingAt(nsis.indexOf("Text") + 1));

        // English words in a German text: checked in English, with English suggestions.
        const QByteArray text = "Er sagte: this is a mistakke here.\n";
        window.openFiles({test::writeFile(dir, "notes.txt", text)});
        view = window.currentEditor();
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(text.indexOf("this") + 1).has_value(), 30000); // not German
        view->checkSpellingIn(text.indexOf("this"), text.indexOf("here") + 4, QStringLiteral("en"));
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(text.indexOf("mistakke") + 1).has_value(), 30000);
        QTRY_VERIFY(window.spellChecker()->isIdle());
        QVERIFY(!view->misspellingAt(text.indexOf("this") + 1)); // English now
        QMenu second;
        view->fillContextMenu(&second, text.indexOf("mistakke") + 1);
        QVERIFY(findAction(&second, QStringLiteral("spellingSuggestion"), QStringLiteral("mistake")));
        // An edit before the range moves it.
        view->replaceRange(0, 2, QStringLiteral("Sie"));
        QTRY_VERIFY(view->misspellingAt(text.indexOf("mistakke") + 2).has_value());
        QVERIFY(!view->misspellingAt(text.indexOf("this") + 2));
        QMenu third;
        view->fillContextMenu(&third, 0);
        findAction(&third, QStringLiteral("spellClearRanges"))->trigger();
        QVERIFY(!view->hasSpellingRanges());
        QTRY_VERIFY(view->misspellingAt(text.indexOf("this") + 2).has_value()); // German again
    }

    // Grammar in the window: marked, corrected from the context menu, and switched off.
    void grammarInTheContextMenu()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);
        const QByteArray text = "Das ist ist gut.\n";
        window.openFiles({test::writeFile(dir, "notes.txt", text)});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->grammarAt(text.indexOf("ist ist") + 5).has_value());
        QMenu menu;
        view->fillContextMenu(&menu, text.indexOf("ist ist") + 5);
        QAction *fix = findAction(&menu, QStringLiteral("grammarFix"));
        QVERIFY(fix);
        fix->trigger();
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("Das ist gut.\n"));

        view->replaceRange(0, 0, QStringLiteral("Hallo,Welt. "));
        QTRY_VERIFY(view->grammarAt(5).has_value());
        values = settings.values();
        values.spellGrammar = false;
        settings.setValues(values);
        QTRY_VERIFY(!view->grammarAt(5).has_value());
    }

    // The toolbar button (Edit > Check Spelling, F7) switches checking and follows the setting.
    void toolbarButton()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        MainWindow window(&settings);
        QTRY_VERIFY_WITH_TIMEOUT(window.spellChecker(), 30000);
        auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("standardToolBar"));
        QAction *toggle = nullptr;
        for (QAction *action : toolbar->actions()) {
            if (action->objectName() == QLatin1String("toggleSpelling"))
                toggle = action;
        }
        QVERIFY(toggle && toggle->isCheckable() && toggle->isChecked());
        QCOMPARE(toggle->shortcut(), QKeySequence(Qt::Key_F7));
        QVERIFY(!toggle->icon().isNull());

        const QByteArray text = "Ein Hauss.\n";
        window.openFiles({test::writeFile(dir, "notes.txt", text)});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(6).has_value(), 30000);
        toggle->trigger(); // off
        QVERIFY(!settings.values().spellEnabled);
        QTRY_VERIFY(!view->misspellingAt(6).has_value());
        values = settings.values();
        values.spellEnabled = true; // e.g. from the preferences: the button follows
        settings.setValues(values);
        QVERIFY(toggle->isChecked());
        QTRY_VERIFY_WITH_TIMEOUT(view->misspellingAt(6).has_value(), 30000);
    }

    // Spelling on, but no dictionary: the status bar says so; gone once one is installed.
    void hintWithoutDictionaries()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        MainWindow window(&settings);
        auto *hint = window.findChild<QToolButton *>(QStringLiteral("spellingHint"));
        QVERIFY(hint);
        QVERIFY(!hint->isHidden());
        install(dir.path(), QStringLiteral("de"));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        QVERIFY(hint->isHidden());
        values.spellEnabled = false;
        values.spellLanguages = {QStringLiteral("fr")}; // not installed, but checking is off
        settings.setValues(values);
        QVERIFY(hint->isHidden());
    }

    // Installed languages are shown ticked as saved and ticked with the mouse.
    void languagesAreTickedWithTheMouse()
    {
        if (!haveGerman())
            QSKIP("dictionary not downloaded (assets-test/dictionaries/README.md)");
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        install(dir.path(), QStringLiteral("en-GB"));
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.spellLanguages = {QStringLiteral("de")};
        settings.setValues(values);
        PreferencesDialog dialog(&settings);
        addDefaultPreferencesPages(dialog);
        dialog.resize(900, 560); // lower than the page
        dialog.show();
        dialog.showPage({PreferencesDialog::tr("Spelling")});
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *languages = dialog.findChild<QTreeWidget *>(QStringLiteral("spellLanguages"));
        QVERIFY(languages && languages->isVisible());
        QTreeWidgetItem *english = nullptr;
        for (int i = 0; i < languages->topLevelItemCount(); ++i)
            if (languages->topLevelItem(i)->data(0, Qt::UserRole).toString() == QLatin1String("en-GB"))
                english = languages->topLevelItem(i);
        QVERIFY(english);
        QCOMPARE(english->checkState(0), Qt::Unchecked);
        // The saved language is shown ticked (it was unticked on opening).
        QCOMPARE(languages->topLevelItem(0)->data(0, Qt::UserRole).toString(), QStringLiteral("de"));
        QCOMPARE(languages->topLevelItem(0)->checkState(0), Qt::Checked);
        // Nothing drawn over the list (the page used to be squeezed below its size).
        auto *download = dialog.findChild<QPushButton *>(QStringLiteral("spellDownload"));
        QVERIFY(download->geometry().top() >= languages->geometry().bottom());
        if (qEnvironmentVariableIsSet("WPLUS_TEST_GRAB"))
            dialog.grab().save(qEnvironmentVariable("WPLUS_TEST_GRAB"));
        // The check box: at the left of the first column.
        const QRect row = languages->visualItemRect(english);
        QStyleOptionViewItem option;
        option.initFrom(languages->viewport());
        option.rect = row;
        option.features = QStyleOptionViewItem::HasCheckIndicator;
        const QRect box = languages->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, languages);
        QTest::mouseClick(languages->viewport(), Qt::LeftButton, {}, box.center());
        QCOMPARE(english->checkState(0), Qt::Checked);
        dialog.apply();
        QCOMPARE(settings.values().spellLanguages, (QStringList{"de", "en-GB"}));
    }

    void installedDictionaries()
    {
        QTemporaryDir dir;
        install(dir.path(), QStringLiteral("de"));
        install(dir.path(), QStringLiteral("en-GB"));
        QCOMPARE(SpellDictionaries::installed(dir.path()), (QStringList{"de", "en-GB"}));
        const auto languages = SpellDictionaries::languagesFor(dir.path(), {QStringLiteral("en-GB"), QStringLiteral("fr")});
        QCOMPARE(languages.size(), size_t(1)); // fr is not installed
        QCOMPARE(languages[0].id, QStringLiteral("en-GB"));
        QVERIFY(SpellDictionaries::displayName(QStringLiteral("de")).startsWith(QStringLiteral("Deutsch")));
    }
};

QTEST_MAIN(TestSpellChecker)
#include "tst_spellchecker.moc"
