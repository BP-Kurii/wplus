// Character table and clipboard history.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/CharacterPanel.h"
#include "app/ClipboardHistory.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QCheckBox>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QSettings>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QtTest>

using namespace wplus;

class TestPanels : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1000, 600);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    EditorView *open(const QByteArray &text, const QString &name = QStringLiteral("a.txt"))
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        return m_window->currentEditor();
    }
    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QString::fromLatin1(name)); }
    static QByteArray text(EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void init()
    {
        // The offscreen platform knows no clipboard owner: the test copies count as made in w+.
        ClipboardHistory::setOwnershipCheck([] { return true; });
        m_dir = std::make_unique<QTemporaryDir>();
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    // ---------------------------------------------------------------- clipboard history

    void historyKeepsTheNewestFirst()
    {
        ClipboardHistory history;
        history.setLimit(3);
        QSignalSpy changed(&history, &ClipboardHistory::changed);
        history.add("one");
        history.add("two");
        history.add("one"); // moves to the top
        QCOMPARE(history.entries(), (QStringList{"one", "two"}));
        history.add("three");
        history.add("four");
        QCOMPARE(history.entries(), (QStringList{"four", "three", "one"})); // the limit
        history.add("four"); // the same again: nothing changes
        history.add(QString());
        history.add(QString(ClipboardHistory::kMaxEntryLength + 1, 'x')); // too long
        QCOMPARE(history.entries().size(), 3);
        QCOMPARE(changed.count(), 5);
        history.remove(1);
        QCOMPARE(history.entries(), (QStringList{"four", "one"}));
        history.clear();
        QVERIFY(history.entries().isEmpty());
    }

    void historyRecordsTheClipboard()
    {
        ClipboardHistory history;
        QGuiApplication::clipboard()->setText("copied once");
        QTRY_COMPARE(history.entries().value(0), QStringLiteral("copied once"));

        // A password manager's entry is left out.
        auto *secret = new QMimeData;
        secret->setText("hunter2");
        secret->setData(QStringLiteral("application/x-qt-windows-mime;value=\"ExcludeClipboardContentFromMonitorProcessing\""),
                        QByteArray(1, '\0'));
        QGuiApplication::clipboard()->setMimeData(secret);
        QTest::qWait(50);
        QVERIFY(!history.entries().contains("hunter2"));
    }

    void excludedFormats()
    {
        QMimeData plain;
        plain.setText("x");
        QVERIFY(!ClipboardHistory::excluded(&plain));
        QMimeData viewerIgnore;
        viewerIgnore.setData(QStringLiteral("application/x-qt-windows-mime;value=\"Clipboard Viewer Ignore\""), "x");
        QVERIFY(ClipboardHistory::excluded(&viewerIgnore));
        QMimeData kde;
        kde.setData(QStringLiteral("x-kde-passwordManagerHint"), "secret");
        QVERIFY(ClipboardHistory::excluded(&kde));
        QMimeData noHistory;
        noHistory.setData(QStringLiteral("application/x-qt-windows-mime;value=\"CanIncludeInClipboardHistory\""),
                          QByteArray(4, '\0'));
        QVERIFY(ClipboardHistory::excluded(&noHistory));
        QMimeData allowed;
        allowed.setData(QStringLiteral("application/x-qt-windows-mime;value=\"CanIncludeInClipboardHistory\""),
                        QByteArray("\x01\x00\x00\x00", 4));
        QVERIFY(!ClipboardHistory::excluded(&allowed));
        QVERIFY(ClipboardHistory::excluded(nullptr));
    }

    void shortenedLines()
    {
        QCOMPARE(ClipboardPanel::shortened("a\r\nb\tc"), QStringLiteral("a⏎b→c"));
        QCOMPARE(ClipboardPanel::shortened(QString(100, 'x'), 10), QString(10, 'x') + QChar(0x2026));
        QCOMPARE(ClipboardPanel::shortened("short", 10), QStringLiteral("short"));
    }

    void historyPanelAndPasteMenu()
    {
        createWindow();
        EditorView *view = open("start\n");
        QVERIFY(!m_window->findChild<ClipboardPanel *>()); // made when first shown
        QGuiApplication::clipboard()->setText("first line\nsecond line");
        QGuiApplication::clipboard()->setText("newest");
        action("clipboardHistory")->trigger();
        auto *panel = m_window->findChild<ClipboardPanel *>();
        QVERIFY(panel && panel->isVisible());
        QListWidget *list = panel->list();
        QTRY_VERIFY(list->count() >= 2);
        QCOMPARE(list->item(0)->text(), QStringLiteral("newest"));
        QCOMPARE(list->item(1)->text(), QStringLiteral("first line⏎second line"));

        view->setSelection(0, 0);
        list->setCurrentRow(1);
        emit list->itemActivated(list->item(1));
        QCOMPARE(text(view), QByteArray("first line\nsecond linestart\n"));

        // Ctrl+Shift+V: a menu at the caret; "1" is the newest entry.
        QTimer::singleShot(0, this, [] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            QVERIFY(menu);
            menu->actions().at(0)->trigger();
            menu->close();
        });
        action("pasteFromHistory")->trigger();
        QVERIFY(text(view).contains("newest"));

        // The menu entry hides and shows the panel.
        action("clipboardHistory")->trigger();
        QVERIFY(!panel->isVisible());
        QVERIFY(!action("clipboardHistory")->isChecked());

        // Copies of other programs are never recorded (a password from KeePass, user's
        // decision 2026-11-12); there is no option for it any more.
        QVERIFY(!panel->findChild<QCheckBox *>("recordExternal"));
        QVERIFY(!ClipboardHistory::shouldRecord(false, nullptr));
        QMimeData plain;
        plain.setText("from another program");
        QVERIFY(!ClipboardHistory::shouldRecord(false, &plain));
        QVERIFY(ClipboardHistory::shouldRecord(true, &plain));
    }

    // ---------------------------------------------------------------- character table

    void codePageFollowsTheEncoding()
    {
        CharacterPanel panel;
        QTableWidget *table = panel.codePageTable();
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("NUL"));
        QCOMPARE(table->item(65, 2)->text(), QStringLiteral("A"));
        QCOMPARE(table->item(65, 1)->text(), QStringLiteral("41"));
        QCOMPARE(table->item(228, 2)->text(), QStringLiteral("ä")); // UTF-8: U+00E4
        QCOMPARE(table->item(228, 4)->text(), QStringLiteral("&auml;"));
        QCOMPARE(table->item(128, 2)->text(), QString(QChar(0x80))); // a C1 control in Unicode
        panel.setEncoding(Encoding::Windows1252);
        QCOMPARE(table->item(128, 2)->text(), QStringLiteral("€"));
        QCOMPARE(table->item(128, 4)->text(), QStringLiteral("&euro;"));
        QVERIFY(!(table->item(0x81, 2)->flags() & Qt::ItemIsEnabled)); // undefined in Windows-1252
        QCOMPARE(table->item(0x81, 3)->text(), QStringLiteral("(undefined)"));

        QSignalSpy insert(&panel, &CharacterPanel::insertRequested);
        table->setCurrentCell(128, 2);
        emit table->itemActivated(table->item(128, 2));
        QCOMPARE(insert.value(0).value(0).toString(), QStringLiteral("€"));
    }

    void unicodeSearch()
    {
        QCOMPARE(CharacterPanel::parseCodePoint("U+20AC"), char32_t(0x20AC));
        QCOMPARE(CharacterPanel::parseCodePoint("20ac"), char32_t(0x20AC));
        QCOMPARE(CharacterPanel::parseCodePoint("0x2192"), char32_t(0x2192));
        QCOMPARE(CharacterPanel::parseCodePoint("#8364"), char32_t(8364));
        QCOMPARE(CharacterPanel::parseCodePoint("&#8364;"), char32_t(8364));
        QCOMPARE(CharacterPanel::parseCodePoint("&euro;"), char32_t(0x20AC));
        QCOMPARE(CharacterPanel::parseCodePoint("&uuml;"), char32_t(0xFC));
        QCOMPARE(CharacterPanel::parseCodePoint("→"), char32_t(0x2192));
        QCOMPARE(CharacterPanel::parseCodePoint("😀"), char32_t(0x1F600));
        QCOMPARE(CharacterPanel::parseCodePoint("&nonsense;"), char32_t(0));
        QCOMPARE(CharacterPanel::parseCodePoint("hello"), char32_t(0));
        QCOMPARE(CharacterPanel::htmlEntity(0x2192), QStringLiteral("&rarr;"));
        QCOMPARE(CharacterPanel::htmlEntity(0x2603), QStringLiteral("&#9731;"));

        CharacterPanel panel;
        QVERIFY(panel.find("U+2192"));
        QCOMPARE(panel.unicodeGrid()->currentItem()->text(), QStringLiteral("→"));
        QVERIFY(panel.blocks()->currentText().startsWith("Arrows"));
        QVERIFY(panel.find("&euro;"));
        QCOMPARE(panel.unicodeGrid()->currentItem()->text(), QStringLiteral("€"));
        QVERIFY(panel.find("U+0E01")); // Thai: not a listed block, its 256 code points are shown
        QCOMPARE(panel.unicodeGrid()->currentItem()->text(), QString(QChar(0x0E01)));
        QCOMPARE(panel.blocks()->currentIndex(), -1);
        QVERIFY(!panel.find("nothing"));
    }

    void characterTableInsertsIntoTheDocument()
    {
        createWindow();
        EditorView *view = open("x\n");
        view->setSelection(0, 0);
        QVERIFY(!m_window->findChild<CharacterPanel *>());
        action("characterTable")->trigger();
        auto *panel = m_window->findChild<CharacterPanel *>();
        QVERIFY(panel && panel->isVisible());
        QVERIFY(panel->find("U+2192"));
        emit panel->unicodeGrid()->itemActivated(panel->unicodeGrid()->currentItem());
        QCOMPARE(text(view), QByteArray("\xE2\x86\x92x\n")); // UTF-8

        // A Windows-1252 document: the table shows its code page; "→" does not exist there.
        m_window->openFiles({test::writeFile(*m_dir, "ansi.txt", "caf\xE9\n")});
        EditorView *ansi = m_window->currentEditor();
        QCOMPARE(ansi->document()->encoding().encoding, Encoding::Windows1252);
        QCOMPARE(panel->codePageTable()->item(128, 2)->text(), QStringLiteral("€"));
        ansi->setSelection(0, 0);
        panel->codePageTable()->setCurrentCell(0xE4, 2);
        emit panel->codePageTable()->itemActivated(panel->codePageTable()->item(0xE4, 2));
        QCOMPARE(text(ansi), QByteArray("\xE4" "caf\xE9\n"));
        emit panel->unicodeGrid()->itemActivated(panel->unicodeGrid()->currentItem()); // "→"
        QVERIFY(m_window->statusBar()->currentMessage().contains("?"));
        QCOMPARE(text(ansi), QByteArray("\xE4?caf\xE9\n"));

        action("characterTable")->trigger();
        QVERIFY(!panel->isVisible());
    }

    // A picture of both panels: WPLUS_SCREENSHOT=<file.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file.png>");
        createWindow();
        open("Some text\n");
        for (const char *copied : {"SELECT * FROM users\nWHERE id = 42;", "https://example.org/download", "a3f1c2"})
            QGuiApplication::clipboard()->setText(QString::fromUtf8(copied));
        action("characterTable")->trigger();
        action("clipboardHistory")->trigger();
        m_window->findChild<CharacterPanel *>()->find("U+2192");
        QTest::qWait(150);
        QVERIFY(m_window->grab().save(target));
    }
};

QTEST_MAIN(TestPanels)
#include "tst_panels.moc"
