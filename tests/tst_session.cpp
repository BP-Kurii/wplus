#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/FolderComparePanel.h"
#include "app/FolderPanel.h"
#include "app/MainWindow.h"
#include "app/SessionStore.h"
#include "editor/EditorView.h"

#include <QSettings>
#include <QAction>
#include <QMenu>
#include <QStatusBar>
#include <QToolButton>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

class TestSession : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir; // fresh per test: settings, session and files
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(bool restoreSession = true, bool backupUnsaved = true)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = restoreSession;
        values.backupUnsaved = backupUnsaved;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }
    EditorView *current() const { return m_window->currentEditor(); }
    static QByteArray contents(const EditorView *view) { return view->document()->read(0, view->document()->size()); }
    int loadedEditors() const { return int(m_window->findChildren<EditorView *>().size()); }
    QString file(const QString &name, const QByteArray &content) { return test::writeFile(*m_dir, name, content); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void storeRoundTrip()
    {
        SessionStore store(m_dir->filePath("session"));
        Session session;
        SessionTab tab;
        tab.id = "a";
        tab.path = m_dir->filePath("x.txt");
        tab.encoding = "windows-1252";
        tab.crlf = true;
        tab.caret = 5;
        tab.anchor = 2;
        tab.firstLine = 7;
        tab.fileSize = 10;
        tab.fileModified = QDateTime::currentDateTime();
        tab.fileModified = tab.fileModified.addMSecs(-tab.fileModified.time().msec()); // stored with ms precision
        tab.split = true;
        tab.secondCaret = 9;
        tab.secondAnchor = 8;
        tab.secondFirstLine = 3;
        tab.indentation = "spaces:2";
        session.tabs.push_back(tab);
        session.active = 0;
        session.outline = true;
        session.folderTree = true;
        session.folderRoot = m_dir->path();
        session.folderCompare = true;
        session.compareLeft = m_dir->filePath("l");
        session.compareRight = m_dir->filePath("r");
        session.jumpsBack = {{"a", 4}, {"a", 40}};
        session.jumpsForward = {{"a", 1}};
        QVERIFY(store.save(session));
        QCOMPARE(store.load(), session);

        // A tab whose backup file is gone and that has no file is dropped.
        SessionTab untitled;
        untitled.id = "b";
        untitled.untitledName = "new 1";
        untitled.modified = untitled.hasBackup = true;
        session.tabs.push_back(untitled);
        QVERIFY(store.save(session));
        QCOMPARE(store.load().tabs.size(), size_t(1));
    }

    // the split editor, a chosen indentation, the jump history and the side panels.
    void viewStateIsKept()
    {
        QByteArray text;
        for (int i = 0; i < 100; ++i)
            text += "line " + QByteArray::number(i) + '\n';
        const QString one = file("one.txt", text);
        const QString two = file("two.txt", "two\n");
        createWindow();
        m_window->openFiles({one});
        EditorView *first = current();
        first->setSelection(first->document()->lineStart(10), first->document()->lineStart(10));
        m_window->findChild<QAction *>("splitEditor")->trigger();
        EditorView *second = m_window->currentPage()->secondEditor();
        QVERIFY(second);
        second->setSelection(first->document()->lineStart(70), first->document()->lineStart(70));
        auto *indent = m_window->findChild<QToolButton *>("indentButton");
        QMetaObject::invokeMethod(indent->menu(), "aboutToShow");
        indent->menu()->findChild<QAction *>("indentTabs")->trigger();
        m_window->findChild<QAction *>("outline")->trigger();
        m_window->findChild<QAction *>("folderTree")->trigger();
        m_window->openFiles({two}); // a jump to another tab
        QVERIFY(m_window->findChild<QAction *>("navigateBack")->isEnabled());
        QVERIFY(m_window->close());

        createWindow();
        QVERIFY(!m_window->findChild<FolderPanel *>()); // nothing made before the session asks for it
        m_window->restoreSession();
        QTRY_VERIFY(m_window->findChild<QAction *>("outline")->isChecked());
        QTRY_VERIFY(m_window->findChild<QAction *>("folderTree")->isChecked());
        QCOMPARE(m_window->findChild<FolderPanel *>()->root(), QFileInfo(m_dir->path()).absoluteFilePath());
        QVERIFY(m_window->findChild<QAction *>("navigateBack")->isEnabled());
        m_window->findChild<QAction *>("navigateBack")->trigger(); // loads one.txt
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->secondEditor());
        QCOMPARE(page->editor()->caretPosition(), page->editor()->document()->lineStart(10));
        QCOMPARE(page->secondEditor()->caretPosition(), page->editor()->document()->lineStart(70));
        QCOMPARE(m_window->findChild<QToolButton *>("indentButton")->text(), QStringLiteral("Tabs: 4"));
    }

    // the folder comparison comes back with its folders (and compares them again).
    void folderComparisonIsKept()
    {
        const QString l = m_dir->filePath("cmpL");
        const QString r = m_dir->filePath("cmpR");
        QDir().mkpath(l);
        QDir().mkpath(r);
        file("cmpL/a.txt", "a");
        createWindow();
        m_window->compareFolders(l, r);
        QVERIFY(m_window->close());

        createWindow();
        QVERIFY(!m_window->findChild<FolderComparePanel *>());
        m_window->restoreSession();
        QTRY_VERIFY(m_window->findChild<FolderComparePanel *>());
        FolderComparePanel *panel = m_window->findChild<FolderComparePanel *>();
        QCOMPARE(panel->leftFolder(), l);
        QCOMPARE(panel->rightFolder(), r);
        QTRY_VERIFY(!panel->isRunning() && panel->model()->comparison());

        // Closed: the folders are kept, the panel is not made at the start.
        m_window->findChild<QAction *>("folderComparison")->setChecked(false);
        QVERIFY(m_window->close());
        createWindow();
        m_window->restoreSession();
        QTest::qWait(50);
        QVERIFY(!m_window->findChild<FolderComparePanel *>());
        m_window->findChild<QAction *>("folderComparison")->setChecked(true);
        panel = m_window->findChild<FolderComparePanel *>();
        QCOMPARE(panel->leftFolder(), l);
        QCOMPARE(panel->rightFolder(), r);
    }

    // Structures applied in the hex view come back with the tab.
    void appliedStructuresAreKept()
    {
        const QString data = file("data.bin", QByteArray("\x01\x00\x02\x00\x03\x00\x00\x00", 8));
        const QString header = file("pair.h", "struct PAIR { unsigned short a; unsigned short b; };\n");
        createWindow();
        m_window->openFiles({data});
        AppliedStructure structure;
        structure.file = header;
        structure.type = QStringLiteral("PAIR");
        structure.offset = 2;
        QString message;
        QVERIFY2(m_window->applyStructure(m_window->currentPage(), structure, &message), qPrintable(message));
        AppliedStructure typed;
        typed.text = QStringLiteral("uint32 last;");
        typed.offset = 4;
        QVERIFY(m_window->applyStructure(m_window->currentPage(), typed, &message));
        QVERIFY(!m_window->applyStructure(m_window->currentPage(), AppliedStructure{{}, QStringLiteral("struct {"), {}, 0, false, false}, &message));
        QVERIFY(message.contains(QLatin1String("line 1")));
        QVERIFY(m_window->close());

        createWindow();
        m_window->restoreSession();
        QTRY_VERIFY(m_window->currentPage() && m_window->currentPage()->structures().size() == 2);
        DocumentPage *page = m_window->currentPage();
        QCOMPARE(page->structures().front(), structure);
        QCOMPARE(page->structures().back(), typed);
        QTRY_VERIFY(page->binary() && page->binary()->overlayStatus().size() == 2);
        const int field = page->binary()->fieldAt(2);
        QVERIFY(field >= 0);
        QCOMPARE(page->binary()->structure()->regions[size_t(field)].value, QStringLiteral("2"));
        m_window->removeStructures(page);
        QVERIFY(page->structures().empty());
    }

    // 010 templates of <data>/structs are applied by their File Mask and ID Bytes, once
    // per tab: removed, they stay away, also after restoring the session; switched off, never.
    void templatesAreAppliedByFileMask()
    {
        QDir(m_dir->path()).mkpath(QStringLiteral("structs"));
        file("structs/a_mask.bt", "// File Mask: *.dat\nuchar maskOnly;\n");
        file("structs/b_both.bt", "//------\n// File Mask: *.dat;*.bin\n//  ID Bytes: DA 7A\n//------\nushort magic <format=hex>;\nuchar rest[4];\n");
        file("structs/c_other.bt", "// File Mask: *.dat\n// ID Bytes: FF FF\nuchar wrong;\n");
        const QString data = file("sample.dat", QByteArray("\xDA\x7A\x00\x01\x02\x03", 6));
        createWindow();
        m_window->openFiles({data});
        QTRY_VERIFY(m_window->currentPage() && m_window->currentPage()->structures().size() == 1);
        DocumentPage *page = m_window->currentPage();
        QCOMPARE(QFileInfo(page->structures().front().file).fileName(), QStringLiteral("b_both.bt")); // mask and ID bytes win
        QTRY_VERIFY(page->binary() && page->binary()->overlayStatus().size() == 1);
        QVERIFY(page->structuresDecided());
        m_window->removeStructures(page);
        QVERIFY(m_window->close());

        createWindow();
        m_window->restoreSession();
        QTRY_VERIFY(m_window->currentPage());
        QTest::qWait(50);
        QVERIFY(m_window->currentPage()->structures().empty()); // removed stays removed
        QVERIFY(m_window->close());

        // Switched off: nothing; text files: nothing.
        QFile::remove(m_dir->filePath("session.json"));
        createWindow(false);
        AppSettingsValues values = m_settings->values();
        values.autoTemplates = false;
        m_settings->setValues(values);
        m_window->openFiles({data, file("notes.dat", "plain text\n")});
        QTest::qWait(50);
        for (const DocumentPage *each : m_window->findChildren<DocumentPage *>())
            QVERIFY(each->structures().empty());
        QCOMPARE(m_window->findChildren<DocumentPage *>().size(), qsizetype(2));
    }

    // Follow mode is kept per tab; the user's own write protection is not mixed up with it.
    void followModeIsKept()
    {
        const QString log = file("app.log", "a\n");
        createWindow();
        m_window->openFiles({log});
        m_window->setFollowing(current(), true);
        QVERIFY(m_window->close());

        createWindow();
        m_window->restoreSession();
        QTRY_VERIFY(current() && m_window->isFollowing(current()));
        m_window->setFollowing(current(), false);
        QVERIFY(!current()->document()->isReadOnly());
    }

    // Preferences > Session: bookmarks are kept only when "keep bookmarks and highlights" is on.
    void bookmarksAreKeptOnlyWhenWanted()
    {
        const QString one = file("one.txt", "one\ntwo\nthree\n");
        for (const bool remember : {true, false}) {
            createWindow();
            AppSettingsValues values = m_settings->values();
            values.rememberMarks = remember;
            m_settings->setValues(values);
            m_window->openFiles({one});
            QVERIFY(current()->document()->marks()->toggleBookmark(4));
            QVERIFY(m_window->close());

            createWindow();
            m_window->restoreSession();
            QCOMPARE(current()->document()->marks()->bookmarks().size(), remember ? size_t(1) : size_t(0));
            QVERIFY(m_window->close());
        }
    }

    void hotExitRestoresAllTabsLazily()
    {
        const QString one = file("one.txt", "one\ntwo\nthree\n");
        const QString two = file("two.txt", "second file\n");
        createWindow();
        m_window->openFiles({one});
        current()->setSelection(4, 7); // "two"
        m_window->openFiles({two});
        current()->document()->insert(0, "X");
        m_window->newDocument();
        current()->document()->insert(0, "draft");
        QVERIFY(m_window->close()); // hot exit: no questions

        createWindow();
        m_window->restoreSession();
        QCOMPARE(m_window->documentCount(), 3);
        QCOMPARE(loadedEditors(), 1); // only the active tab is loaded
        QCOMPARE(tabs()->currentIndex(), 2);
        QCOMPARE(contents(current()), QByteArray("draft"));
        QVERIFY(current()->document()->isModified());
        QCOMPARE(current()->document()->displayName(), QStringLiteral("new 1"));

        tabs()->setCurrentIndex(1); // loads the second tab now
        QCOMPARE(loadedEditors(), 2);
        QCOMPARE(contents(current()), QByteArray("Xsecond file\n"));
        QVERIFY(current()->document()->isModified());
        QVERIFY(current()->document()->save());
        QCOMPARE(test::readFile(two), QByteArray("Xsecond file\n"));

        tabs()->setCurrentIndex(0);
        QCOMPARE(contents(current()), QByteArray("one\ntwo\nthree\n"));
        QVERIFY(!current()->document()->isModified());
        QCOMPARE(current()->selectionStart(), 4);
        QCOMPARE(current()->selectionEnd(), 7);

        m_window->newDocument(); // numbering continues after the restored "new 1"
        QCOMPARE(current()->document()->displayName(), QStringLiteral("new 2"));
    }

    // an unsaved classic Mac file keeps CR through hot exit.
    void unsavedCrFileKeepsItsLineEnding()
    {
        const QString mac = file("mac.txt", "a\rb\r");
        createWindow();
        m_window->openFiles({mac});
        current()->document()->insert(0, "x\n");
        QVERIFY(m_window->close());
        createWindow();
        m_window->restoreSession();
        QCOMPARE(current()->document()->lineEnding(), Document::LineEnding::CR);
        QCOMPARE(contents(current()), QByteArray("x\na\nb\n"));
        QVERIFY(current()->document()->save());
        QCOMPARE(test::readFile(mac), QByteArray("x\ra\rb\r"));
    }

    void crashRecoveryUsesThePeriodicBackup()
    {
        const QString path = file("draft.txt", "saved text\n");
        createWindow();
        m_window->openFiles({path});
        current()->document()->insert(0, "unsaved ");
        m_window->saveSessionNow(); // what the timer does a few seconds after a change
        m_window.reset();           // "crash": no closeEvent

        createWindow();
        m_window->restoreSession();
        QCOMPARE(contents(current()), QByteArray("unsaved saved text\n"));
        QVERIFY(current()->document()->isModified());
        QCOMPARE(test::readFile(path), QByteArray("saved text\n")); // the file itself is untouched
    }

    void fileChangedOnDiskSinceTheSessionIsReported()
    {
        const QString path = file("changed.txt", "old\n");
        createWindow();
        m_window->openFiles({path});
        current()->document()->insert(0, "mine ");
        m_window->saveSessionNow();
        m_window.reset();
        QTest::qWait(20);
        test::writeFile(*m_dir, "changed.txt", "changed by someone else\n");

        createWindow();
        m_window->restoreSession();
        QCOMPARE(contents(current()), QByteArray("mine old\n")); // the unsaved version wins
        QVERIFY(m_window->statusBar()->currentMessage().contains("changed.txt"));
    }

    void missingFileIsDroppedWithAMessage()
    {
        const QString kept = file("kept.txt", "kept\n");
        const QString gone = file("gone.txt", "gone\n");
        createWindow();
        m_window->openFiles({kept, gone});
        QVERIFY(m_window->close());
        QVERIFY(QFile::remove(gone));

        createWindow();
        m_window->restoreSession(); // the active tab is gone.txt
        QCOMPARE(m_window->documentCount(), 1);
        QCOMPARE(contents(current()), QByteArray("kept\n"));
        QVERIFY(m_window->statusBar()->currentMessage().contains("gone.txt"));
    }

    void withoutBackupsUnsavedChangesAreNotKept()
    {
        const QString path = file("plain.txt", "text\n");
        createWindow(true, false);
        m_window->openFiles({path});
        current()->document()->insert(0, "lost ");
        m_window->saveSessionNow();
        m_window.reset();

        createWindow(true, false);
        m_window->restoreSession();
        QCOMPARE(m_window->documentCount(), 1);
        QCOMPARE(contents(current()), QByteArray("text\n")); // reopened as it is on disk
        QVERIFY(QDir(m_dir->filePath("session/backup")).isEmpty());
    }

    void shutdownKeepsSmallDocumentsAndStopsForLargeOnes()
    {
        createWindow();
        AppSettingsValues values = m_settings->values();
        values.backupLimitMb = 1;
        m_settings->setValues(values);

        m_window->newDocument();
        current()->document()->insert(0, "small draft");
        QVERIFY(m_window->prepareForShutdown(false)); // fits the limit: nothing to ask

        m_window->newDocument();
        current()->document()->insert(0, QByteArray(2 * 1024 * 1024, 'x'));
        QVERIFY(!m_window->prepareForShutdown(false)); // too large for a backup: stop the shutdown

        // The small document was kept anyway; the large one is in the session without its text.
        createWindow();
        m_window->restoreSession();
        QCOMPARE(m_window->documentCount(), 1);
        QCOMPARE(contents(current()), QByteArray("small draft"));
    }

    void disabledSessionRestoresNothing()
    {
        const QString path = file("a.txt", "a\n");
        createWindow();
        m_window->openFiles({path});
        QVERIFY(m_window->close());
        QVERIFY(QFile::exists(m_dir->filePath("session/session.json")));

        createWindow(false);
        m_window->restoreSession();
        QCOMPARE(m_window->documentCount(), 0);
        QVERIFY(m_window->close());
        QVERIFY(!QFile::exists(m_dir->filePath("session/session.json"))); // cleared on exit
    }
};

QTEST_MAIN(TestSession)
#include "tst_session.moc"
